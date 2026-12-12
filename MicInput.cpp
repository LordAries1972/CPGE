// MicInput.cpp - see MicInput.h.
#include "MicInput.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <vector>

#if defined(PLATFORM_WINDOWS)
    #ifndef NOMINMAX
        #define NOMINMAX
    #endif
    #include <windows.h>
    #include <mmdeviceapi.h>
    #include <audioclient.h>
    #include <functiondiscoverykeys_devpkey.h>
    #include <ksmedia.h>
    #pragma comment(lib, "ole32.lib")
#elif defined(PLATFORM_MACOS) || defined(PLATFORM_LINUX)
    // Declarations only: the one MINIAUDIO_IMPLEMENTATION is compiled in MiniaudioStream.cpp (Linux and the Metal build).
    #include "miniaudio.h"
#endif

double MicInput::NowSeconds()
{
    using namespace std::chrono;
    return duration_cast<duration<double>>(steady_clock::now().time_since_epoch()).count();
}

bool MicInput::Supported()
{
    #if defined(PLATFORM_WINDOWS) || defined(PLATFORM_MACOS) || defined(PLATFORM_LINUX)
        return true;
    #else
        return false;
    #endif
}

MicPitch MicInput::Read() const
{
    MicPitch p;
    p.seq = m_seq.load(std::memory_order_acquire);                  // (acquire: the values below were stored before the sequence rose)
    p.midi = m_midi.load(std::memory_order_relaxed);
    p.level = m_level.load(std::memory_order_relaxed);
    p.voiced = m_voiced.load(std::memory_order_relaxed);
    p.time = m_time.load(std::memory_order_relaxed);
    return p;
}

// ---- the analysis (worker thread) ----------------------------------------------------------------------------------------------------------------
// Appends mono kRate samples; every kHop new samples the newest kWin are analysed.  The window slides by a memmove of 768 floats per hop.
void MicInput::Push(const float* x, size_t n)
{
    for (size_t i = 0; i < n; ++i)
    {
        if (m_fill == kWin)
        {
            std::memmove(m_buf, m_buf + kHop, sizeof(float) * (kWin - kHop));
            m_fill = kWin - kHop;
        }
        m_buf[m_fill++] = x[i];
        if (m_fill == kWin) Analyse(m_buf);
    }
}

// YIN: d(tau) = sum (x[j] - x[j + tau])^2 over half the window, normalised by its running mean (d'), the first lag whose d' dips under the
// threshold and then stops falling is the period; parabolic interpolation refines it.  An unvoiced frame (too quiet, or no clear dip)
// publishes voiced = false and keeps the last pitch for display smoothing on the game's side.
void MicInput::Analyse(const float* win)
{
    constexpr int W = kWin / 2;
    constexpr int tauMin = kRate / 1000, tauMax = kRate / 70;          // 1000 Hz .. 70 Hz
    static_assert(tauMax < W, "the YIN window must hold two periods of the lowest note");
    double e = 0.0;
    for (int j = 0; j < kWin; ++j) e += static_cast<double>(win[j]) * win[j];
    const float rms = static_cast<float>(std::sqrt(e / kWin));
    const float db = (rms > 1.0e-7f) ? 20.0f * std::log10(rms) : -140.0f;
    const float level = (db <= -60.0f) ? 0.0f : ((db >= 0.0f) ? 1.0f : (db + 60.0f) / 60.0f);
    bool voiced = false;
    float midi = 0.0f;
    if (db > -48.0f)                                                     // the noise floor: quieter frames are not a voice
    {
        m_diff[0] = 1.0f;
        double run = 0.0;
        int tau = -1;
        for (int t = 1; t <= tauMax; ++t)
        {
            float d = 0.0f;
            for (int j = 0; j < W; ++j) { const float v = win[j] - win[j + t]; d += v * v; }
            run += d;
            m_diff[t] = (run > 0.0) ? static_cast<float>(d * t / run) : 1.0f;   // the cumulative mean normalised difference
        }
        for (int t = tauMin; t <= tauMax; ++t)
            if (m_diff[t] < 0.15f) { while (t + 1 <= tauMax && m_diff[t + 1] < m_diff[t]) ++t; tau = t; break; }
        if (tau < 0)                                                     // no dip under the threshold: the global minimum, if it is clear enough
        {
            int b = tauMin;
            for (int t = tauMin + 1; t <= tauMax; ++t) if (m_diff[t] < m_diff[b]) b = t;
            if (m_diff[b] < 0.25f) tau = b;
        }
        if (tau > 0)
        {
            float ft = static_cast<float>(tau);
            if (tau > 1 && tau < tauMax)
            {
                const float a = m_diff[tau - 1], b = m_diff[tau], c = m_diff[tau + 1], den = a - 2.0f * b + c;
                if (std::fabs(den) > 1.0e-9f) ft += 0.5f * (a - c) / den;
            }
            const float hz = static_cast<float>(kRate) / ft;
            midi = 69.0f + 12.0f * std::log2(hz / 440.0f);
            voiced = midi > 30.0f && midi < 90.0f;
        }
    }
    if (voiced) m_midi.store(midi, std::memory_order_relaxed);
    m_level.store(level, std::memory_order_relaxed);
    m_voiced.store(voiced, std::memory_order_relaxed);
    m_time.store(NowSeconds(), std::memory_order_relaxed);
    m_seq.fetch_add(1, std::memory_order_release);
}

// ================================================================================================================================================
#if defined(PLATFORM_WINDOWS)
// ---- WASAPI ------------------------------------------------------------------------------------------------------------------------------------
namespace
{
    struct MicWin
    {
        IMMDevice* dev = nullptr; IAudioClient* client = nullptr; IAudioCaptureClient* cap = nullptr; WAVEFORMATEX* fmt = nullptr;
        bool isFloat = false; int bits = 16, ch = 1; double step = 1.0, acc = 0.0, sum = 0.0; int cnt = 0;
        std::atomic<int> state{ 0 };                                     // 0 opening, 1 open, 2 failed (the worker reports to Open)
    };
    template <class T> void MicRelease(T*& p) { if (p) { p->Release(); p = nullptr; } }
}

bool MicInput::Open()
{
    if (IsOpen()) return true;
    Close();
    MicWin* w = new MicWin();
    m_impl = w;
    m_quit.store(false); m_fill = 0;
    m_thread = std::thread([this] { Worker(); });
    for (int i = 0; i < 300 && w->state.load(std::memory_order_acquire) == 0; ++i) Sleep(10);   // up to 3 s for the device to open
    if (w->state.load(std::memory_order_acquire) != 1) { Close(); return false; }
    m_open.store(true, std::memory_order_release);
    return true;
}

void MicInput::Close()
{
    m_quit.store(true);
    if (m_thread.joinable()) m_thread.join();
    delete static_cast<MicWin*>(m_impl); m_impl = nullptr;
    m_open.store(false, std::memory_order_release);
    m_voiced.store(false); m_level.store(0.0f);
    m_name.clear();
}

// The worker owns every COM object: it opens the default capture device, then every 10 ms converts whatever arrived to mono, decimates it
// to kRate with a box filter and feeds the analysis.  A device that vanishes (unplugged) ends the loop; the game sees IsOpen() still true
// but no new readings (seq stops rising) and may Close / Open again.
void MicInput::Worker()
{
    MicWin& w = *static_cast<MicWin*>(m_impl);
    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    IMMDeviceEnumerator* en = nullptr;
    bool ok = SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), reinterpret_cast<void**>(&en)))
           && SUCCEEDED(en->GetDefaultAudioEndpoint(eCapture, eConsole, &w.dev))
           && SUCCEEDED(w.dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(&w.client)))
           && SUCCEEDED(w.client->GetMixFormat(&w.fmt));
    if (ok)
    {
        w.ch = (std::max)(1, static_cast<int>(w.fmt->nChannels)); w.bits = w.fmt->wBitsPerSample;
        w.isFloat = w.fmt->wFormatTag == WAVE_FORMAT_IEEE_FLOAT
                 || (w.fmt->wFormatTag == WAVE_FORMAT_EXTENSIBLE && reinterpret_cast<WAVEFORMATEXTENSIBLE*>(w.fmt)->SubFormat == KSDATAFORMAT_SUBTYPE_IEEE_FLOAT);
        w.step = static_cast<double>(w.fmt->nSamplesPerSec) / kRate;
        ok = (w.isFloat ? w.bits == 32 : (w.bits == 16 || w.bits == 24 || w.bits == 32))
          && SUCCEEDED(w.client->Initialize(AUDCLNT_SHAREMODE_SHARED, 0, 2000000 /* 200 ms */, 0, w.fmt, nullptr))
          && SUCCEEDED(w.client->GetService(__uuidof(IAudioCaptureClient), reinterpret_cast<void**>(&w.cap)))
          && SUCCEEDED(w.client->Start());
    }
    if (ok)                                                               // the device's friendly name, for the start window
    {
        IPropertyStore* ps = nullptr;
        if (SUCCEEDED(w.dev->OpenPropertyStore(STGM_READ, &ps)))
        {
            PROPVARIANT v; PropVariantInit(&v);
            if (SUCCEEDED(ps->GetValue(PKEY_Device_FriendlyName, &v)) && v.vt == VT_LPWSTR && v.pwszVal) m_name = v.pwszVal;
            PropVariantClear(&v); ps->Release();
        }
    }
    MicRelease(en);
    w.state.store(ok ? 1 : 2, std::memory_order_release);
    float mono[1024];
    int nm = 0;
    while (ok && !m_quit.load(std::memory_order_relaxed))
    {
        Sleep(10);
        UINT32 packet = 0;
        while (SUCCEEDED(w.cap->GetNextPacketSize(&packet)) && packet > 0)
        {
            BYTE* data = nullptr; UINT32 frames = 0; DWORD flags = 0;
            if (FAILED(w.cap->GetBuffer(&data, &frames, &flags, nullptr, nullptr))) { ok = false; break; }
            const bool silent = (flags & AUDCLNT_BUFFERFLAGS_SILENT) != 0;
            const int bytes = w.bits / 8;
            for (UINT32 f = 0; f < frames; ++f)
            {
                float m = 0.0f;
                if (!silent)
                    for (int c = 0; c < w.ch; ++c)
                    {
                        const BYTE* p = data + (static_cast<size_t>(f) * w.ch + c) * bytes;
                        float v;
                        if (w.isFloat) std::memcpy(&v, p, 4);
                        else if (w.bits == 16) { int16_t s; std::memcpy(&s, p, 2); v = s / 32768.0f; }
                        else if (w.bits == 24) { const int32_t s = (static_cast<int32_t>(p[2]) << 24 | static_cast<int32_t>(p[1]) << 16 | static_cast<int32_t>(p[0]) << 8) >> 8; v = s / 8388608.0f; }
                        else { int32_t s; std::memcpy(&s, p, 4); v = static_cast<float>(s / 2147483648.0); }
                        m += v;
                    }
                // box-filter decimation to kRate: each output sample is the mean of the input samples in its period
                w.sum += m / static_cast<float>(w.ch); ++w.cnt; w.acc += 1.0;
                if (w.acc >= w.step)
                {
                    w.acc -= w.step;
                    mono[nm++] = static_cast<float>(w.sum / w.cnt); w.sum = 0.0; w.cnt = 0;
                    if (nm == 1024) { Push(mono, 1024); nm = 0; }
                }
            }
            w.cap->ReleaseBuffer(frames);
        }
        if (nm > 0) { Push(mono, static_cast<size_t>(nm)); nm = 0; }
    }
    if (w.client) w.client->Stop();
    MicRelease(w.cap); MicRelease(w.client); MicRelease(w.dev);
    if (w.fmt) { CoTaskMemFree(w.fmt); w.fmt = nullptr; }
    if (SUCCEEDED(co)) CoUninitialize();
}

// ================================================================================================================================================
#elif defined(PLATFORM_MACOS) || defined(PLATFORM_LINUX)
// ---- miniaudio -----------------------------------------------------------------------------------------------------------------------------------
namespace
{
    // The audio callback writes, the worker reads: a single-producer single-consumer ring of 32768 floats (2 s at 16 kHz).
    struct MicMa
    {
        ma_device dev;
        static constexpr uint32_t kRing = 32768;
        float ring[kRing];
        std::atomic<uint32_t> w{ 0 }, r{ 0 };
        bool started = false;
    };
    void MicMaCallback(ma_device* d, void* /*out*/, const void* in, ma_uint32 frames)
    {
        MicMa* m = static_cast<MicMa*>(d->pUserData);
        if (!m || !in) return;
        const float* x = static_cast<const float*>(in);
        uint32_t w = m->w.load(std::memory_order_relaxed);
        const uint32_t r = m->r.load(std::memory_order_acquire);
        for (ma_uint32 i = 0; i < frames; ++i)
        {
            if (w - r >= MicMa::kRing) break;                            // the worker fell 2 s behind: drop the rest (never block audio)
            m->ring[w % MicMa::kRing] = x[i]; ++w;
        }
        m->w.store(w, std::memory_order_release);
    }
}

bool MicInput::Open()
{
    if (IsOpen()) return true;
    Close();
    MicMa* m = new MicMa();
    ma_device_config cfg = ma_device_config_init(ma_device_type_capture);
    cfg.capture.format = ma_format_f32; cfg.capture.channels = 1; cfg.sampleRate = kRate;
    cfg.dataCallback = MicMaCallback; cfg.pUserData = m;
    if (ma_device_init(nullptr, &cfg, &m->dev) != MA_SUCCESS) { delete m; return false; }
    m_impl = m;
    char nm[256] = {}; size_t len = 0;
    if (ma_device_get_name(&m->dev, ma_device_type_capture, nm, sizeof(nm), &len) == MA_SUCCESS) m_name.assign(nm, nm + len);   // (ASCII names; others show raw bytes)
    if (ma_device_start(&m->dev) != MA_SUCCESS) { ma_device_uninit(&m->dev); delete m; m_impl = nullptr; m_name.clear(); return false; }
    m->started = true;
    m_quit.store(false); m_fill = 0;
    m_thread = std::thread([this] { Worker(); });
    m_open.store(true, std::memory_order_release);
    return true;
}

void MicInput::Close()
{
    m_quit.store(true);
    if (m_thread.joinable()) m_thread.join();
    if (MicMa* m = static_cast<MicMa*>(m_impl)) { if (m->started) ma_device_uninit(&m->dev); delete m; }
    m_impl = nullptr;
    m_open.store(false, std::memory_order_release);
    m_voiced.store(false); m_level.store(0.0f);
    m_name.clear();
}

// Drains the ring every 10 ms into the analysis.
void MicInput::Worker()
{
    MicMa& m = *static_cast<MicMa*>(m_impl);
    float chunk[1024];
    while (!m_quit.load(std::memory_order_relaxed))
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        for (;;)
        {
            const uint32_t w = m.w.load(std::memory_order_acquire);
            uint32_t r = m.r.load(std::memory_order_relaxed);
            const uint32_t n = (std::min)(w - r, 1024u);
            if (n == 0) break;
            for (uint32_t i = 0; i < n; ++i) chunk[i] = m.ring[(r + i) % MicMa::kRing];
            m.r.store(r + n, std::memory_order_release);
            Push(chunk, n);
        }
    }
}

// ================================================================================================================================================
#else
// ---- no capture backend (Android, iOS / iPadOS) ---------------------------------------------------------------------------------------------------
bool MicInput::Open() { return false; }
void MicInput::Close() { m_open.store(false); m_name.clear(); }
void MicInput::Worker() {}
#endif
