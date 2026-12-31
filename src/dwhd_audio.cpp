#include "dwhd_audio.h"
#include <atomic>
#include <algorithm>
#include <stdio.h>
#include <string.h>

namespace DWHD {

static const MCIDEVICEID FAKE_CDAUDIO_DEV = 1;
static const int NUM_BUFFERS = 4;
static const int CHUNK_BYTES = 16384; // ~93ms at 44.1kHz 16-bit stereo

static CRITICAL_SECTION g_audioCS;
static bool g_audioCSInit = false;
static HANDLE g_audioThread = nullptr;
static HANDLE g_wakeEvent = nullptr;
static std::atomic<bool> g_threadExit{false};
static std::atomic<bool> g_isPlaying{false};
static std::atomic<DWORD> g_auxVol{0xFFFFFFFFu};
static std::atomic<int> g_curTrackAtom{2};
static uint32_t g_missingTrackLoggedMask = 0;

static bool g_cmdPending = false;
static bool g_cmdPlay = false;
static int g_cmdFromTrack = 2;
static int g_cmdToTrack = 3; // exclusive upper track bound when > fromTrack, or inclusive? Handle cleanly!
static bool g_deviceOpen = false;
static DWORD g_timeFormat = MCI_FORMAT_TMSF;

struct WavInfo {
    FILE* fp = nullptr;
    WAVEFORMATEX wfx = {};
    uint32_t dataStart = 0;
    uint32_t dataSize = 0;
    uint32_t dataPos = 0;
};

static bool OpenTrackWav(int trackNum, WavInfo& out) {
    out = {};
    char path[MAX_PATH];
    snprintf(path, sizeof(path), "%s\\Music\\track%02d.wav", g_gameDir, trackNum);
    FILE* f = fopen(path, "rb");
    if (!f && g_langDir[0]) {
        char altPath[MAX_PATH];
        snprintf(altPath, sizeof(altPath), "%s\\Music\\track%02d.wav", g_langDir, trackNum);
        f = fopen(altPath, "rb");
        if (f) strncpy_s(path, altPath, _TRUNCATE);
    }
    if (!f) {
        if (trackNum >= 0 && trackNum < 32 && !(g_missingTrackLoggedMask & (1u << trackNum))) {
            g_missingTrackLoggedMask |= (1u << trackNum);
            DWHD_Log("Audio: could not open %s (tip: reinstall from .zip/.cue/.bin to extract CD music tracks)", path);
        }
        return false;
    }

    char riff[12];
    if (fread(riff, 1, 12, f) != 12 || memcmp(riff, "RIFF", 4) != 0 || memcmp(riff + 8, "WAVE", 4) != 0) {
        fclose(f);
        return false;
    }

    bool gotFmt = false, gotData = false;
    while (!feof(f)) {
        char id[4];
        uint32_t sz = 0;
        if (fread(id, 1, 4, f) != 4 || fread(&sz, 4, 1, f) != 1) break;
        if (memcmp(id, "fmt ", 4) == 0) {
            uint32_t toRead = std::min<uint32_t>(sz, sizeof(WAVEFORMATEX));
            if (fread(&out.wfx, 1, toRead, f) == toRead) {
                gotFmt = true;
            }
            if (sz > toRead) fseek(f, (long)(sz - toRead), SEEK_CUR);
            if (sz & 1) fseek(f, 1, SEEK_CUR);
        } else if (memcmp(id, "data", 4) == 0) {
            out.dataStart = (uint32_t)ftell(f);
            out.dataSize = sz;
            gotData = true;
            break;
        } else {
            fseek(f, (long)(sz + (sz & 1)), SEEK_CUR);
        }
    }

    if (!gotFmt || !gotData || out.wfx.wFormatTag != WAVE_FORMAT_PCM || out.wfx.wBitsPerSample != 16 ||
        out.wfx.nChannels == 0 || out.wfx.nSamplesPerSec == 0) {
        DWHD_Log("Audio: unsupported WAV format in %s", path);
        fclose(f);
        return false;
    }

    out.fp = f;
    out.dataPos = 0;
    DWHD_Log("Audio: playing track %02d (%u Hz, %u ch, %u bytes)",
             trackNum, (unsigned)out.wfx.nSamplesPerSec, (unsigned)out.wfx.nChannels, (unsigned)out.dataSize);
    return true;
}

static void CloseTrackWav(WavInfo& w) {
    if (w.fp) {
        fclose(w.fp);
        w.fp = nullptr;
    }
}

static void ApplyVolumeToPcm16(int16_t* samples, size_t count) {
    DWORD vol = g_auxVol.load();
    // Note: DroidWorks's sithSoundMixer_UpdateMusicVolume drives auxSetVolume directly from
    // dw_settingMusicVol (which is synced bidirectionally with g_cfg.musicVolume), so do not
    // multiply by g_cfg.musicVolume a second time.
    float gl = (float)(vol & 0xFFFF) / 65535.0f;
    float gr = (float)((vol >> 16) & 0xFFFF) / 65535.0f;
    if (gl >= 0.999f && gr >= 0.999f) return;
    for (size_t i = 0; i + 1 < count; i += 2) {
        samples[i]     = (int16_t)(samples[i] * gl);
        samples[i + 1] = (int16_t)(samples[i + 1] * gr);
    }
}

static DWORD WINAPI AudioThreadProc(LPVOID) {
    HWAVEOUT hwo = nullptr;
    WAVEHDR hdrs[NUM_BUFFERS] = {};
    uint8_t bufs[NUM_BUFFERS][CHUNK_BYTES] = {};
    HANDLE doneEvent = CreateEventA(nullptr, FALSE, FALSE, nullptr);

    WavInfo curWav = {};
    int curTrack = 0;
    int endTrack = 0; // exclusive
    bool active = false;

    auto stopPlayback = [&]() {
        if (hwo) {
            waveOutReset(hwo);
            for (int i = 0; i < NUM_BUFFERS; ++i) {
                if (hdrs[i].dwFlags & WHDR_PREPARED) {
                    waveOutUnprepareHeader(hwo, &hdrs[i], sizeof(WAVEHDR));
                }
            }
            waveOutClose(hwo);
            hwo = nullptr;
        }
        CloseTrackWav(curWav);
        active = false;
        g_isPlaying.store(false);
    };

    auto startTrack = [&](int track) -> bool {
        CloseTrackWav(curWav);
        if (!OpenTrackWav(track, curWav)) return false;

        if (!hwo) {
            MMRESULT mr = waveOutOpen(&hwo, WAVE_MAPPER, &curWav.wfx, (DWORD_PTR)doneEvent, 0, CALLBACK_EVENT);
            if (mr != MMSYSERR_NOERROR) {
                DWHD_Log("Audio: waveOutOpen failed (%u)", (unsigned)mr);
                CloseTrackWav(curWav);
                hwo = nullptr;
                return false;
            }
            for (int i = 0; i < NUM_BUFFERS; ++i) {
                memset(&hdrs[i], 0, sizeof(WAVEHDR));
                hdrs[i].lpData = (LPSTR)bufs[i];
                hdrs[i].dwBufferLength = CHUNK_BYTES;
                hdrs[i].dwFlags = WHDR_DONE;
            }
        }
        active = true;
        g_curTrackAtom.store(track);
        g_isPlaying.store(true);
        return true;
    };

    HANDLE waitHandles[2] = { g_wakeEvent, doneEvent };

    while (!g_threadExit.load()) {
        // Check for pending MCI command
        bool hasCmd = false, doPlay = false;
        int fromT = 0, toT = 0;
        EnterCriticalSection(&g_audioCS);
        if (g_cmdPending) {
            hasCmd = true;
            doPlay = g_cmdPlay;
            fromT = g_cmdFromTrack;
            toT = g_cmdToTrack;
            g_cmdPending = false;
        }
        LeaveCriticalSection(&g_audioCS);

        if (hasCmd) {
            stopPlayback();
            if (doPlay) {
                curTrack = fromT;
                endTrack = toT;
                if (endTrack <= curTrack) endTrack = curTrack + 1;
                if (!startTrack(curTrack)) {
                    stopPlayback();
                }
            }
        }

        if (active && hwo && curWav.fp) {
            bool anyQueued = false;
            for (int i = 0; i < NUM_BUFFERS; ++i) {
                if ((hdrs[i].dwFlags & WHDR_DONE) || !(hdrs[i].dwFlags & WHDR_INQUEUE)) {
                    if (hdrs[i].dwFlags & WHDR_PREPARED) {
                        waveOutUnprepareHeader(hwo, &hdrs[i], sizeof(WAVEHDR));
                    }
                    uint32_t remain = curWav.dataSize - curWav.dataPos;
                    if (remain == 0) {
                        // Advance to next track if range > 1
                        if (curTrack + 1 < endTrack) {
                            curTrack++;
                            CloseTrackWav(curWav);
                            if (!OpenTrackWav(curTrack, curWav)) {
                                endTrack = curTrack;
                                break;
                            }
                            g_curTrackAtom.store(curTrack);
                            remain = curWav.dataSize;
                        } else {
                            continue;
                        }
                    }
                    uint32_t toRead = std::min<uint32_t>(CHUNK_BYTES, remain);
                    toRead &= ~3u; // align to 4-byte stereo 16-bit frame
                    if (toRead == 0) continue;

                    size_t got = fread(bufs[i], 1, toRead, curWav.fp);
                    if (got == 0) {
                        curWav.dataPos = curWav.dataSize;
                        continue;
                    }
                    curWav.dataPos += (uint32_t)got;
                    ApplyVolumeToPcm16((int16_t*)bufs[i], got / 2);

                    memset(&hdrs[i], 0, sizeof(WAVEHDR));
                    hdrs[i].lpData = (LPSTR)bufs[i];
                    hdrs[i].dwBufferLength = (DWORD)got;
                    waveOutPrepareHeader(hwo, &hdrs[i], sizeof(WAVEHDR));
                    waveOutWrite(hwo, &hdrs[i], sizeof(WAVEHDR));
                    anyQueued = true;
                } else {
                    anyQueued = true;
                }
            }

            // Check if track finished and all buffers drained
            if (curWav.dataPos >= curWav.dataSize && curTrack + 1 >= endTrack) {
                bool stillPlaying = false;
                for (int i = 0; i < NUM_BUFFERS; ++i) {
                    if (!(hdrs[i].dwFlags & WHDR_DONE) && (hdrs[i].dwFlags & WHDR_INQUEUE)) {
                        stillPlaying = true;
                        break;
                    }
                }
                if (!stillPlaying && !anyQueued) {
                    DWHD_Log("Audio: finished track %02d", curTrack);
                    stopPlayback();
                }
            }
        }

        WaitForMultipleObjects(2, waitHandles, FALSE, active ? 30 : 200);
    }

    stopPlayback();
    CloseHandle(doneEvent);
    return 0;
}

void AudioInit() {
    if (g_audioCSInit) return;
    InitializeCriticalSection(&g_audioCS);
    g_audioCSInit = true;
}

static void EnsureAudioThreadStarted() {
    if (!g_audioCSInit) AudioInit();
    if (!g_audioThread) {
        g_threadExit.store(false);
        g_wakeEvent = CreateEventA(nullptr, FALSE, FALSE, nullptr);
        g_audioThread = CreateThread(nullptr, 0, AudioThreadProc, nullptr, 0, nullptr);
        DWHD_Log("Audio: CD-Audio WAV streamer thread started");
    }
}

void AudioShutdown() {
    if (!g_audioCSInit) return;
    g_threadExit.store(true);
    if (g_wakeEvent) SetEvent(g_wakeEvent);
    // Do not WaitForSingleObject under DllMain loader lock
}

MCIERROR WINAPI Hook_mciSendCommandA(MCIDEVICEID IDDevice, UINT uMsg, DWORD_PTR fdwCommand, DWORD_PTR dwParam) {
    switch (uMsg) {
    case MCI_OPEN: {
        EnsureAudioThreadStarted();
        auto* p = (MCI_OPEN_PARMSA*)dwParam;
        if (p) {
            p->wDeviceID = FAKE_CDAUDIO_DEV;
        }
        g_deviceOpen = true;
        DWHD_Log("MCI_OPEN -> wDeviceID=%u", (unsigned)FAKE_CDAUDIO_DEV);
        return 0;
    }
    case MCI_CLOSE: {
        if (!g_audioCSInit) AudioInit();
        DWHD_Log("MCI_CLOSE (dev=%u)", (unsigned)IDDevice);
        EnterCriticalSection(&g_audioCS);
        g_cmdPending = true;
        g_cmdPlay = false;
        LeaveCriticalSection(&g_audioCS);
        if (g_wakeEvent) SetEvent(g_wakeEvent);
        g_deviceOpen = false;
        return 0;
    }
    case MCI_SET: {
        auto* p = (MCI_SET_PARMS*)dwParam;
        if (p && (fdwCommand & MCI_SET_TIME_FORMAT)) {
            g_timeFormat = p->dwTimeFormat;
        }
        return 0;
    }
    case MCI_PLAY: {
        EnsureAudioThreadStarted();
        auto* p = (MCI_PLAY_PARMS*)dwParam;
        int fromTrack = 2;
        int toTrack = 14;
        if (p) {
            if (fdwCommand & MCI_FROM) {
                fromTrack = (int)(p->dwFrom & 0xFF);
            }
            if (fdwCommand & MCI_TO) {
                toTrack = (int)(p->dwTo & 0xFF);
            } else {
                toTrack = fromTrack + 1;
            }
        }
        DWHD_Log("MCI_PLAY flags=0x%X from=%d to=%d", (unsigned)fdwCommand, fromTrack, toTrack);
        EnterCriticalSection(&g_audioCS);
        g_cmdPending = true;
        g_cmdPlay = true;
        g_cmdFromTrack = fromTrack;
        g_cmdToTrack = toTrack;
        g_curTrackAtom.store(fromTrack);
        LeaveCriticalSection(&g_audioCS);
        g_isPlaying.store(true);
        if (g_wakeEvent) SetEvent(g_wakeEvent);
        return 0;
    }
    case MCI_STOP:
    case MCI_PAUSE: {
        if (!g_audioCSInit) AudioInit();
        DWHD_Log("MCI_STOP/PAUSE (%u)", uMsg);
        EnterCriticalSection(&g_audioCS);
        g_cmdPending = true;
        g_cmdPlay = false;
        LeaveCriticalSection(&g_audioCS);
        g_isPlaying.store(false);
        if (g_wakeEvent) SetEvent(g_wakeEvent);
        return 0;
    }
    case MCI_STATUS: {
        auto* p = (MCI_STATUS_PARMS*)dwParam;
        if (p && (fdwCommand & MCI_STATUS_ITEM)) {
            switch (p->dwItem) {
            case MCI_STATUS_MODE:
                p->dwReturn = g_isPlaying.load() ? MCI_MODE_PLAY : MCI_MODE_STOP;
                return 0;
            case MCI_STATUS_NUMBER_OF_TRACKS:
                p->dwReturn = 13;
                return 0;
            case MCI_STATUS_READY:
            case MCI_CDA_STATUS_TYPE_TRACK:
                p->dwReturn = (p->dwItem == MCI_STATUS_READY) ? TRUE : MCI_CDA_TRACK_AUDIO;
                return 0;
            case MCI_STATUS_MEDIA_PRESENT:
                p->dwReturn = TRUE;
                return 0;
            case MCI_STATUS_CURRENT_TRACK:
                p->dwReturn = (DWORD_PTR)g_curTrackAtom.load();
                return 0;
            default:
                p->dwReturn = 0;
                return 0;
            }
        }
        return 0;
    }
    default:
        return 0;
    }
}

UINT WINAPI Hook_auxGetNumDevs() {
    return 1;
}

MMRESULT WINAPI Hook_auxGetDevCapsA(UINT_PTR uDeviceID, LPAUXCAPSA pac, UINT cbac) {
    if (!pac || cbac < sizeof(AUXCAPSA)) return MMSYSERR_INVALPARAM;
    memset(pac, 0, cbac);
    pac->wMid = 1;
    pac->wPid = 1;
    pac->vDriverVersion = 0x0100;
    lstrcpynA(pac->szPname, "DroidWorks HD CD Audio", MAXPNAMELEN);
    pac->wTechnology = AUXCAPS_CDAUDIO;
    pac->dwSupport = AUXCAPS_VOLUME | AUXCAPS_LRVOLUME;
    return MMSYSERR_NOERROR;
}

MMRESULT WINAPI Hook_auxGetVolume(UINT uDeviceID, LPDWORD pdwVolume) {
    if (!pdwVolume) return MMSYSERR_INVALPARAM;
    *pdwVolume = g_auxVol.load();
    return MMSYSERR_NOERROR;
}

MMRESULT WINAPI Hook_auxSetVolume(UINT uDeviceID, DWORD dwVolume) {
    (void)uDeviceID;
    g_auxVol.store(dwVolume);
    return MMSYSERR_NOERROR;
}

} // namespace DWHD
