#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <ctype.h>
#include <vector>
#include <string>
#include "dwhd_iso.h"

namespace DWHD {

struct IsoReader {
    HANDLE   hFile = INVALID_HANDLE_VALUE;
    uint64_t fileSize = 0;
    uint32_t sectorSize = 2048;
    uint32_t dataOffset = 0;

    bool Open(const char* path) {
        hFile = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, nullptr,
                            OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (hFile == INVALID_HANDLE_VALUE) return false;
        LARGE_INTEGER li = {};
        if (!GetFileSizeEx(hFile, &li)) { Close(); return false; }
        fileSize = (uint64_t)li.QuadPart;

        struct Layout { uint32_t secSz; uint32_t off; };
        const Layout layouts[3] = {
            { 2048, 0  }, // standard ISO
            { 2352, 16 }, // BIN Mode 1 / 2352
            { 2352, 24 }  // BIN Mode 2 / 2352
        };

        uint8_t pvd[2048];
        for (int i = 0; i < 3; ++i) {
            sectorSize = layouts[i].secSz;
            dataOffset = layouts[i].off;
            if (ReadSector(16, pvd) && pvd[0] == 1 && memcmp(pvd + 1, "CD001", 5) == 0) {
                return true;
            }
        }
        Close();
        return false;
    }

    void Close() {
        if (hFile != INVALID_HANDLE_VALUE) {
            CloseHandle(hFile);
            hFile = INVALID_HANDLE_VALUE;
        }
    }

    bool ReadSector(uint32_t lba, uint8_t out2048[2048]) {
        uint64_t pos = (uint64_t)lba * (uint64_t)sectorSize + (uint64_t)dataOffset;
        if (pos + 2048 > fileSize) return false;
        LARGE_INTEGER li = {};
        li.QuadPart = (LONGLONG)pos;
        if (!SetFilePointerEx(hFile, li, nullptr, FILE_BEGIN)) return false;
        DWORD read = 0;
        return ReadFile(hFile, out2048, 2048, &read, nullptr) && read == 2048;
    }

    bool ReadRawBytes(uint64_t offset, void* buf, DWORD len) {
        if (offset + len > fileSize) return false;
        LARGE_INTEGER li = {};
        li.QuadPart = (LONGLONG)offset;
        if (!SetFilePointerEx(hFile, li, nullptr, FILE_BEGIN)) return false;
        DWORD read = 0;
        return ReadFile(hFile, buf, len, &read, nullptr) && read == len;
    }
};

struct IsoFileEntry {
    std::string relPath; // e.g. "DroidWorks.exe" or "Movie\\Opening.san"
    uint32_t    lba;
    uint32_t    size;
};

static uint32_t ReadLE32(const uint8_t* p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static bool ShouldExtractRootFile(const char* name) {
    const char* keep[] = {
        "DroidWorks.exe",
        "dwCD.gob",
        "dwHD.gob",
        "dwMin.gob",
        "dwStream.gob",
        "Launch.exe",
        "Readme.txt",
        "Lisezmoi.txt",
        "Troubleshooting Guide.doc"
    };
    for (int i = 0; i < (int)(sizeof(keep) / sizeof(keep[0])); ++i) {
        if (_stricmp(name, keep[i]) == 0) return true;
    }
    return false;
}

static void CollectIsoDir(IsoReader& iso, uint32_t dirLba, uint32_t dirLen,
                          const std::string& prefix, bool inMovieDir,
                          std::vector<IsoFileEntry>& outFiles) {
    if (dirLen == 0 || dirLen > 4 * 1024 * 1024) return;
    uint32_t numSectors = (dirLen + 2047) / 2048;
    std::vector<uint8_t> data((size_t)numSectors * 2048);
    for (uint32_t s = 0; s < numSectors; ++s) {
        if (!iso.ReadSector(dirLba + s, data.data() + (size_t)s * 2048)) return;
    }

    uint32_t pos = 0;
    while (pos < dirLen) {
        uint8_t recLen = data[pos];
        if (recLen == 0) {
            pos = ((pos / 2048) + 1) * 2048;
            continue;
        }
        if (pos + recLen > data.size() || recLen < 33) break;

        uint32_t eLba  = ReadLE32(&data[pos + 2]);
        uint32_t eLen  = ReadLE32(&data[pos + 10]);
        uint8_t  flags = data[pos + 25];
        uint8_t  nLen  = data[pos + 32];

        if (nLen > 0 && pos + 33 + nLen <= data.size()) {
            // Skip "." (0x00) and ".." (0x01)
            if (!(nLen == 1 && (data[pos + 33] == 0x00 || data[pos + 33] == 0x01))) {
                std::string name((const char*)&data[pos + 33], nLen);
                size_t semi = name.find(';');
                if (semi != std::string::npos) name.resize(semi);
                while (!name.empty() && name.back() == '.') name.pop_back();

                bool isDir = (flags & 0x02) != 0;
                if (isDir) {
                    if (!inMovieDir && _stricmp(name.c_str(), "Movie") == 0) {
                        CollectIsoDir(iso, eLba, eLen, "Movie\\", true, outFiles);
                    }
                } else {
                    if (inMovieDir || ShouldExtractRootFile(name.c_str())) {
                        IsoFileEntry fe;
                        fe.relPath = prefix + name;
                        fe.lba = eLba;
                        fe.size = eLen;
                        outFiles.push_back(fe);
                    }
                }
            }
        }
        pos += recLen;
    }
}

struct CueAudioTrack {
    int      trackNum;
    uint32_t startLba;
    uint32_t endLba; // exclusive
};

static bool ParseCueFile(const char* cuePath, std::string& outBinName, std::vector<CueAudioTrack>& outTracks) {
    outBinName.clear();
    outTracks.clear();

    FILE* f = nullptr;
    if (fopen_s(&f, cuePath, "r") != 0 || !f) return false;

    int curTrack = 0;
    bool curIsAudio = false;
    std::vector<std::pair<int, uint32_t>> allTracks;
    std::vector<bool> allIsAudio;

    char line[512];
    while (fgets(line, sizeof(line), f)) {
        const char* p = line;
        while (*p == ' ' || *p == '\t') ++p;

        if (_strnicmp(p, "FILE ", 5) == 0 && outBinName.empty()) {
            const char* q1 = strchr(p, '"');
            if (q1) {
                const char* q2 = strchr(q1 + 1, '"');
                if (q2) outBinName.assign(q1 + 1, (size_t)(q2 - (q1 + 1)));
            }
        } else if (_strnicmp(p, "TRACK ", 6) == 0) {
            int tnum = 0;
            char ttype[32] = {};
            if (sscanf(p + 6, "%d %31s", &tnum, ttype) == 2) {
                curTrack = tnum;
                curIsAudio = (_stricmp(ttype, "AUDIO") == 0);
            }
        } else if (_strnicmp(p, "INDEX 01 ", 9) == 0 && curTrack > 0) {
            int mm = 0, ss = 0, ff = 0;
            if (sscanf(p + 9, "%d:%d:%d", &mm, &ss, &ff) == 3) {
                uint32_t lba = (uint32_t)((mm * 60 + ss) * 75 + ff);
                allTracks.push_back({ curTrack, lba });
                allIsAudio.push_back(curIsAudio);
            }
        }
    }
    fclose(f);

    for (size_t i = 0; i < allTracks.size(); ++i) {
        if (!allIsAudio[i]) continue;
        CueAudioTrack t;
        t.trackNum = allTracks[i].first;
        t.startLba = allTracks[i].second;
        t.endLba   = (i + 1 < allTracks.size()) ? allTracks[i + 1].second : 0; // 0 = until EOF
        outTracks.push_back(t);
    }
    return true;
}

static bool ExtractAudioTrackWav(IsoReader& iso, const CueAudioTrack& tr, const char* dstWavPath) {
    if (iso.sectorSize != 2352) return false;
    uint32_t totalSectors = (uint32_t)(iso.fileSize / 2352);
    uint32_t endLba = (tr.endLba > tr.startLba && tr.endLba <= totalSectors) ? tr.endLba : totalSectors;
    if (endLba <= tr.startLba) return false;

    uint32_t numSectors = endLba - tr.startLba;
    uint64_t dataBytes64 = (uint64_t)numSectors * 2352ull;
    if (dataBytes64 > 0x7FFFFFFFull) return false;
    uint32_t dataBytes = (uint32_t)dataBytes64;

    HANDLE hOut = CreateFileA(dstWavPath, GENERIC_WRITE, 0, nullptr,
                              CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hOut == INVALID_HANDLE_VALUE) return false;

    // Standard 44-byte PCM WAV header (44100 Hz, 16-bit, stereo)
    uint8_t hdr[44] = {};
    memcpy(hdr + 0, "RIFF", 4);
    uint32_t riffSz = 36 + dataBytes;
    memcpy(hdr + 4, &riffSz, 4);
    memcpy(hdr + 8, "WAVEfmt ", 8);
    uint32_t fmtSz = 16;
    uint16_t audioFmt = 1, channels = 2, blockAlign = 4, bitsPerSample = 16;
    uint32_t sampleRate = 44100, byteRate = 44100 * 4;
    memcpy(hdr + 16, &fmtSz, 4);
    memcpy(hdr + 20, &audioFmt, 2);
    memcpy(hdr + 22, &channels, 2);
    memcpy(hdr + 24, &sampleRate, 4);
    memcpy(hdr + 28, &byteRate, 4);
    memcpy(hdr + 32, &blockAlign, 2);
    memcpy(hdr + 34, &bitsPerSample, 2);
    memcpy(hdr + 36, "data", 4);
    memcpy(hdr + 40, &dataBytes, 4);

    DWORD written = 0;
    if (!WriteFile(hOut, hdr, 44, &written, nullptr) || written != 44) {
        CloseHandle(hOut);
        return false;
    }

    const uint32_t kChunkSectors = 64; // ~150 KB per read
    std::vector<uint8_t> buf((size_t)kChunkSectors * 2352);
    uint32_t cur = tr.startLba;
    while (cur < endLba) {
        uint32_t batch = (endLba - cur < kChunkSectors) ? (endLba - cur) : kChunkSectors;
        DWORD bytes = batch * 2352;
        if (!iso.ReadRawBytes((uint64_t)cur * 2352ull, buf.data(), bytes) ||
            !WriteFile(hOut, buf.data(), bytes, &written, nullptr) || written != bytes) {
            CloseHandle(hOut);
            return false;
        }
        cur += batch;
    }

    CloseHandle(hOut);
    return true;
}

static bool EnsureDirRecursive(const char* path) {
    char tmp[MAX_PATH];
    strncpy_s(tmp, path, _TRUNCATE);
    for (char* p = tmp + 3; *p; ++p) {
        if (*p == '\\' || *p == '/') {
            char saved = *p;
            *p = 0;
            CreateDirectoryA(tmp, nullptr);
            *p = saved;
        }
    }
    CreateDirectoryA(tmp, nullptr);
    DWORD a = GetFileAttributesA(tmp);
    return (a != INVALID_FILE_ATTRIBUTES) && ((a & FILE_ATTRIBUTE_DIRECTORY) != 0);
}

bool ExtractDroidWorksFromImage(const char* imagePath,
                                const char* destDir,
                                bool frenchUi,
                                IsoProgressCb progressCb,
                                void* userData,
                                char* outError,
                                int outErrorSize) {
    auto setErr = [&](const char* msg) {
        if (outError && outErrorSize > 0) strncpy_s(outError, (size_t)outErrorSize, msg, _TRUNCATE);
    };
    if (outError && outErrorSize > 0) outError[0] = 0;

    std::string binPath = imagePath;
    std::string cuePath;
    std::vector<CueAudioTrack> audioTracks;

    // Resolve .cue <-> .bin pair automatically
    size_t dot = binPath.rfind('.');
    std::string ext = (dot != std::string::npos) ? binPath.substr(dot) : "";
    if (_stricmp(ext.c_str(), ".cue") == 0) {
        cuePath = binPath;
        std::string binName;
        if (ParseCueFile(cuePath.c_str(), binName, audioTracks) && !binName.empty()) {
            size_t slash = cuePath.find_last_of("\\/");
            std::string dir = (slash != std::string::npos) ? cuePath.substr(0, slash + 1) : "";
            binPath = dir + binName;
        }
    } else if (_stricmp(ext.c_str(), ".bin") == 0 && dot != std::string::npos) {
        std::string candCue = binPath.substr(0, dot) + ".cue";
        if (GetFileAttributesA(candCue.c_str()) != INVALID_FILE_ATTRIBUTES) {
            cuePath = candCue;
            std::string dummyBin;
            ParseCueFile(cuePath.c_str(), dummyBin, audioTracks);
        }
    }

    IsoReader iso;
    if (!iso.Open(binPath.c_str())) {
        setErr(frenchUi
                   ? "Image CD invalide ou illisible (format ISO 9660 non trouve)."
                   : "Invalid or unreadable CD image (ISO 9660 filesystem not found).");
        return false;
    }

    uint8_t pvd[2048];
    if (!iso.ReadSector(16, pvd)) {
        iso.Close();
        setErr("Impossible de lire le secteur PVD ISO 9660.");
        return false;
    }

    uint32_t rootLba = ReadLE32(pvd + 156 + 2);
    uint32_t rootLen = ReadLE32(pvd + 156 + 10);

    std::vector<IsoFileEntry> files;
    CollectIsoDir(iso, rootLba, rootLen, "", false, files);

    bool hasExe = false;
    for (const auto& fe : files) {
        if (_stricmp(fe.relPath.c_str(), "DroidWorks.exe") == 0) { hasExe = true; break; }
    }
    if (!hasExe) {
        iso.Close();
        setErr(frenchUi
                   ? "Ce fichier .bin/.iso ne contient pas DroidWorks.exe."
                   : "This .bin/.iso image does not contain DroidWorks.exe.");
        return false;
    }

    if (!EnsureDirRecursive(destDir)) {
        iso.Close();
        setErr(frenchUi
                   ? "Impossible de creer le dossier de destination (droits insuffisants ?)."
                   : "Unable to create destination folder (insufficient permissions?).");
        return false;
    }

    char subDir[MAX_PATH];
    _snprintf_s(subDir, sizeof(subDir), _TRUNCATE, "%s\\Movie", destDir);
    CreateDirectoryA(subDir, nullptr);
    _snprintf_s(subDir, sizeof(subDir), _TRUNCATE, "%s\\Player", destDir);
    CreateDirectoryA(subDir, nullptr);

    int totalSteps = (int)files.size() + (int)audioTracks.size();
    int curStep = 0;

    uint8_t secBuf[2048];
    for (const auto& fe : files) {
        ++curStep;
        if (progressCb) {
            char msg[256];
            _snprintf_s(msg, sizeof(msg), _TRUNCATE,
                        frenchUi ? "Extraction : %s (%d/%d)..." : "Extracting: %s (%d/%d)...",
                        fe.relPath.c_str(), curStep, totalSteps);
            progressCb(msg, (curStep * 100) / (totalSteps > 0 ? totalSteps : 1), userData);
        }

        char dstPath[MAX_PATH];
        _snprintf_s(dstPath, sizeof(dstPath), _TRUNCATE, "%s\\%s", destDir, fe.relPath.c_str());

        HANDLE hOut = CreateFileA(dstPath, GENERIC_WRITE, 0, nullptr,
                                  CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (hOut == INVALID_HANDLE_VALUE) {
            iso.Close();
            setErr(frenchUi
                       ? "Impossible d'ecrire les fichiers dans le dossier choisi."
                       : "Unable to write files into the selected folder.");
            return false;
        }

        uint32_t remaining = fe.size;
        uint32_t lba = fe.lba;
        while (remaining > 0) {
            if (!iso.ReadSector(lba, secBuf)) {
                CloseHandle(hOut);
                iso.Close();
                setErr("Erreur de lecture dans l'image .bin/.iso.");
                return false;
            }
            DWORD toWrite = (remaining < 2048) ? remaining : 2048;
            DWORD written = 0;
            if (!WriteFile(hOut, secBuf, toWrite, &written, nullptr) || written != toWrite) {
                CloseHandle(hOut);
                iso.Close();
                setErr("Erreur d'ecriture sur le disque (espace insuffisant ?).");
                return false;
            }
            remaining -= toWrite;
            ++lba;
        }
        CloseHandle(hOut);
    }

    // Extract Red Book CD-Audio tracks into Music\track02.wav..trackXX.wav if .cue present
    if (!audioTracks.empty()) {
        _snprintf_s(subDir, sizeof(subDir), _TRUNCATE, "%s\\Music", destDir);
        CreateDirectoryA(subDir, nullptr);

        for (const auto& tr : audioTracks) {
            ++curStep;
            if (progressCb) {
                char msg[256];
                _snprintf_s(msg, sizeof(msg), _TRUNCATE,
                            frenchUi ? "Extraction musique : track%02d.wav (%d/%d)..."
                                     : "Extracting music: track%02d.wav (%d/%d)...",
                            tr.trackNum, curStep, totalSteps);
                progressCb(msg, (curStep * 100) / (totalSteps > 0 ? totalSteps : 1), userData);
            }
            char wavPath[MAX_PATH];
            _snprintf_s(wavPath, sizeof(wavPath), _TRUNCATE, "%s\\Music\\track%02d.wav", destDir, tr.trackNum);
            ExtractAudioTrackWav(iso, tr, wavPath);
        }
    }

    iso.Close();
    return true;
}

} // namespace DWHD
