// SongDecoder.cpp - see SongDecoder.h.
#include "SongDecoder.h"
#include <cstring>
#include <cstdint>
#include <string>

#if defined(PLATFORM_WINDOWS)
    #ifndef NOMINMAX
        #define NOMINMAX
    #endif
    #include <windows.h>
    #include <mfapi.h>
    #include <mfidl.h>
    #include <mfreadwrite.h>
    #include <mferror.h>
    #pragma comment(lib, "mfplat.lib")
    #pragma comment(lib, "mfreadwrite.lib")
    #pragma comment(lib, "mfuuid.lib")
#elif defined(PLATFORM_MACOS) || defined(PLATFORM_LINUX)
    // miniaudio (./include/miniaudio.h, public domain / MIT-0) carries its own MP3, FLAC and WAV decoders, so neither platform needs a
    // system codec library.  Declarations only here: the one MINIAUDIO_IMPLEMENTATION is compiled in MiniaudioStream.cpp (Linux) and the
    // Metal build's miniaudio unit (macOS).
    #include "miniaudio.h"
#endif

#if defined(PLATFORM_WINDOWS)
// Averages `ch` interleaved channels into one and decimates srcRate -> rate with a running box filter: every output sample is the mean of
// the input samples that fall in its period.  Cheap, and the band-limiting is plenty for onset and pitch analysis below ~5 kHz.
namespace
{
    struct SdDecimator
    {
        double step = 1.0, acc = 0.0, sum = 0.0; int count = 0;
        void Feed(const float* x, size_t frames, int ch, std::vector<float>& out)
        {
            const float inv = 1.0f / static_cast<float>(ch);
            for (size_t f = 0; f < frames; ++f)
            {
                float m = 0.0f;
                for (int c = 0; c < ch; ++c) m += x[f * static_cast<size_t>(ch) + static_cast<size_t>(c)];
                sum += m * inv; ++count; acc += 1.0;
                if (acc >= step) { out.push_back(static_cast<float>(sum / count)); sum = 0.0; count = 0; acc -= step; }
            }
        }
    };
}

bool SongDecoder::DecodeMono(const std::wstring& path, int rate, std::vector<float>& out, double& seconds, const std::atomic<bool>* cancel)
{
    out.clear(); seconds = 0.0;
    if (rate <= 0) return false;
    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (FAILED(MFStartup(MF_VERSION, MFSTARTUP_NOSOCKET))) { if (SUCCEEDED(co)) CoUninitialize(); return false; }
    bool ok = false;
    IMFSourceReader* reader = nullptr;
    IMFMediaType* want = nullptr;
    IMFMediaType* got = nullptr;
    do
    {
        if (FAILED(MFCreateSourceReaderFromURL(path.c_str(), nullptr, &reader))) break;
        reader->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_ALL_STREAMS), FALSE);
        reader->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM), TRUE);
        if (FAILED(MFCreateMediaType(&want))) break;
        want->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
        want->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_Float);                                      // the mp3 decoder produces float natively
        want->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 32);
        if (FAILED(reader->SetCurrentMediaType(static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM), nullptr, want))) break;
        if (FAILED(reader->GetCurrentMediaType(static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM), &got))) break;
        UINT32 srcRate = 0, ch = 0;
        got->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &srcRate);
        got->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &ch);
        if (srcRate == 0 || ch == 0 || ch > 8) break;
        PROPVARIANT dur; PropVariantInit(&dur);
        if (SUCCEEDED(reader->GetPresentationAttribute(static_cast<DWORD>(MF_SOURCE_READER_MEDIASOURCE), MF_PD_DURATION, &dur)) && dur.vt == VT_UI8)
        {
            seconds = static_cast<double>(dur.uhVal.QuadPart) / 1.0e7;
            out.reserve(static_cast<size_t>(seconds * rate) + 4096);                             // one allocation for the whole song
        }
        PropVariantClear(&dur);
        SdDecimator dec; dec.step = static_cast<double>(srcRate) / static_cast<double>(rate);
        if (dec.step < 1.0) dec.step = 1.0;                                                     // (never upsample: a low-rate file keeps its own rate)
        for (;;)
        {
            if (cancel && cancel->load(std::memory_order_relaxed)) { out.clear(); break; }
            DWORD flags = 0; IMFSample* sample = nullptr;
            if (FAILED(reader->ReadSample(static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM), 0, nullptr, &flags, nullptr, &sample))) break;
            if (flags & MF_SOURCE_READERF_ENDOFSTREAM) { if (sample) sample->Release(); ok = true; break; }
            if (!sample) continue;
            IMFMediaBuffer* buf = nullptr;
            if (SUCCEEDED(sample->ConvertToContiguousBuffer(&buf)))
            {
                BYTE* data = nullptr; DWORD len = 0;
                if (SUCCEEDED(buf->Lock(&data, nullptr, &len)))
                {
                    dec.Feed(reinterpret_cast<const float*>(data), len / (sizeof(float) * ch), static_cast<int>(ch), out);
                    buf->Unlock();
                }
                buf->Release();
            }
            sample->Release();
        }
    } while (false);
    if (got) got->Release();
    if (want) want->Release();
    if (reader) reader->Release();
    MFShutdown();
    if (SUCCEEDED(co)) CoUninitialize();
    if (!ok) out.clear();
    if (ok && seconds <= 0.0) seconds = static_cast<double>(out.size()) / static_cast<double>(rate);
    return ok && !out.empty();
}

#elif defined(PLATFORM_MACOS) || defined(PLATFORM_LINUX)
// macOS and Linux: miniaudio's ma_decoder reads the file (UTF-8 path) and converts to f32 mono at `rate` itself (its linear resampler with a
// low-pass: plenty for onset and pitch analysis).  Decoded in 4096-frame blocks so `cancel` is seen within a few milliseconds.
bool SongDecoder::DecodeMono(const std::wstring& path, int rate, std::vector<float>& out, double& seconds, const std::atomic<bool>* cancel)
{
    out.clear(); seconds = 0.0;
    if (rate <= 0) return false;
    std::string utf8;                                                                           // ma_decoder takes a UTF-8 path (wchar_t is UTF-32 on both)
    for (wchar_t c : path)
    {
        const uint32_t u = static_cast<uint32_t>(c);
        if (u < 0x80) utf8.push_back(static_cast<char>(u));
        else if (u < 0x800) { utf8.push_back(static_cast<char>(0xC0 | (u >> 6))); utf8.push_back(static_cast<char>(0x80 | (u & 0x3F))); }
        else if (u < 0x10000) { utf8.push_back(static_cast<char>(0xE0 | (u >> 12))); utf8.push_back(static_cast<char>(0x80 | ((u >> 6) & 0x3F))); utf8.push_back(static_cast<char>(0x80 | (u & 0x3F))); }
        else { utf8.push_back(static_cast<char>(0xF0 | (u >> 18))); utf8.push_back(static_cast<char>(0x80 | ((u >> 12) & 0x3F))); utf8.push_back(static_cast<char>(0x80 | ((u >> 6) & 0x3F))); utf8.push_back(static_cast<char>(0x80 | (u & 0x3F))); }
    }
    ma_decoder_config cfg = ma_decoder_config_init(ma_format_f32, 1, static_cast<ma_uint32>(rate));
    ma_decoder dec;
    if (ma_decoder_init_file(utf8.c_str(), &cfg, &dec) != MA_SUCCESS) return false;
    ma_uint64 total = 0;
    if (ma_decoder_get_length_in_pcm_frames(&dec, &total) == MA_SUCCESS && total > 0) out.reserve(static_cast<size_t>(total) + 4096);
    float block[4096];
    bool ok = true;
    for (;;)
    {
        if (cancel && cancel->load(std::memory_order_relaxed)) { ok = false; break; }
        ma_uint64 got = 0;
        const ma_result r = ma_decoder_read_pcm_frames(&dec, block, 4096, &got);
        out.insert(out.end(), block, block + got);
        if (r != MA_SUCCESS || got < 4096) break;
    }
    ma_decoder_uninit(&dec);
    if (!ok) { out.clear(); return false; }
    seconds = static_cast<double>(out.size()) / static_cast<double>(rate);
    return !out.empty();
}

#else
bool SongDecoder::DecodeMono(const std::wstring&, int, std::vector<float>& out, double& seconds, const std::atomic<bool>*)
{
    out.clear(); seconds = 0.0;
    return false;                                                                               // no analysis decoder on this platform
}
#endif
