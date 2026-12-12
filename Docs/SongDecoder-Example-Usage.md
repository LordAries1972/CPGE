# SongDecoder - decode a song to mono samples for analysis (SongDecoder.h / SongDecoder.cpp)

`static bool SongDecoder::DecodeMono(const std::wstring& path, int rate, std::vector<float>& out, double& seconds, const std::atomic<bool>* cancel = nullptr)`

Decodes an mp3 (or any format the OS decoder reads) to one channel of float samples at `rate` Hz, for beat / onset / pitch
analysis - not for playback. Run it on a worker thread: a 4-minute song takes a fraction of a second to a second.

| Platform | Decoder |
| --- | --- |
| Windows | Media Foundation source reader (float output), channels averaged, box-filter decimation (links mfplat / mfreadwrite / mfuuid) |
| macOS | miniaudio `ma_decoder` (f32, mono, resampled to `rate`). Needs the miniaudio implementation compiled into the macOS build |
| Linux desktops | miniaudio `ma_decoder`, exactly as on macOS. `./include/miniaudio.h` holds its own MP3, FLAC and WAV decoders, so no system codec library (FFmpeg, libmpg123 ...) is needed; the implementation is compiled once in `MiniaudioStream.cpp`, already part of the Linux build |
| Android, iPhone, iPad | not supported: returns false |

miniaudio reads **MP3, FLAC and WAV** on macOS and Linux; Media Foundation on Windows also reads AAC / M4A and WMA.

`out` is reserved once from the file's duration; `seconds` is the length. Set `*cancel` to true to abort (e.g. on shutdown):
the call returns false with `out` empty.

```cpp
std::vector<float> pcm; double secs = 0.0;
if (SongDecoder::DecodeMono(L"Assets/MySong.mp3", 11025, pcm, secs, &g_quit))
    AnalyseOnsets(pcm, 11025);
```

Used by Music Master 2027's chart worker (`MusicMasterCore.inl`, `MmWorker` / `MmAnalyse`).
