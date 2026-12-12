// SongDecoder.h
//
// Decodes a whole compressed song (mp3, and whatever else the platform decoder reads) into MONO float samples at a chosen
// rate, for ANALYSIS (beat / onset / pitch detection), never for playback.  Independent of the engine (Platform.h only),
// so it can be copied into the master CPGE project with MidiInput.
//
//   Windows : Media Foundation source reader (mfplat / mfreadwrite), asked for 32-bit float PCM, then mixed to mono and
//             decimated by an averaging (box) filter to `rate`.  Call from a worker thread: it initialises COM (MTA) and
//             Media Foundation for its own use and shuts both down again.
//   macOS   : miniaudio's ma_decoder (./include/miniaudio.h: built-in MP3 / FLAC / WAV decoders, no system codec library),
//   Linux   : which converts to f32 mono at `rate` itself.  The miniaudio implementation is compiled once elsewhere in the
//             engine (MiniaudioStream.cpp on Linux); this file includes only its declarations.
//   others  : returns false (no decoder wired: Android, iOS / iPadOS).
//
// Cost: a 4-minute mp3 decodes in roughly a quarter to half a second on a desktop CPU; the output at 11025 Hz is about
// 2.6 million floats (10 MB) - keep it only as long as the analysis needs it.  `cancel` (optional) is polled between
// blocks so a worker can be stopped promptly at exit.
#pragma once

#include "Platform.h"
#include <atomic>
#include <string>
#include <vector>

class SongDecoder
{
public:
    // Fills `out` with mono samples (-1..1) at `rate` Hz.  `seconds` receives the song's length.  False on any failure
    // (missing file, unsupported format, cancelled); `out` is then empty.
    static bool DecodeMono(const std::wstring& path, int rate, std::vector<float>& out, double& seconds, const std::atomic<bool>* cancel = nullptr);
};
