#pragma once
#include <stdint.h>

namespace DWHD {

typedef void (*IsoProgressCb)(const char* statusText, int percent, void* userData);

// Extracts Star Wars: DroidWorks directly from a .zip, .bin, .cue, or .iso archive/image
// into destDir (DroidWorks.exe, dw*.gob, Movie\*, Player\, and Music\trackXX.wav if .cue present).
// Works with Archive.org .zip downloads, Mode1/2352 .bin, Mode2/2352 .bin, and 2048-byte .iso (EN & FR).
bool ExtractDroidWorksFromImage(const char* imagePath,
                                const char* destDir,
                                bool frenchUi,
                                IsoProgressCb progressCb,
                                void* userData,
                                char* outError,
                                int outErrorSize);

} // namespace DWHD
