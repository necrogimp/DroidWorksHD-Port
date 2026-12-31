#pragma once
#include <stdint.h>

namespace DWHD {

typedef void (*IsoProgressCb)(const char* statusText, int percent, void* userData);

// Extracts Star Wars: DroidWorks directly from a .bin, .cue, or .iso CD image
// into destDir (DroidWorks.exe, dw*.gob, Movie\*, Player\, and Music\trackXX.wav if .cue present).
// Works with Mode1/2352 .bin, Mode2/2352 .bin, and standard 2048-byte .iso (both EN & FR).
bool ExtractDroidWorksFromImage(const char* imagePath,
                                const char* destDir,
                                bool frenchUi,
                                IsoProgressCb progressCb,
                                void* userData,
                                char* outError,
                                int outErrorSize);

} // namespace DWHD
