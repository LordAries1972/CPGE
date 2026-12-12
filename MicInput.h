// MicInput.h
//
// A small, INDEPENDENT live-microphone PITCH reader for CPGE (no engine dependencies beyond Platform.h), written to be copied into the master
// CPGE project as-is, like MidiInput.  It opens the system's default recording device, follows the singer's voice and publishes, many times a
// second, the note being sung (a fractional MIDI note: 60.0 = middle C, 60.5 = a quarter tone sharp), how loud it is and whether it is a
// VOICED, pitched sound at all (breath, consonants and room noise are not).
//
//   Windows : WASAPI shared-mode capture on the default capture endpoint (eCapture / eConsole), read by the worker thread every 10 ms.
//             COM is initialised (MTA) on that thread only.  Links ole32 (already part of every Windows build of the engine).
//   macOS   : miniaudio capture device (./include/miniaudio.h; the implementation is the engine's single miniaudio unit), asked for
//   Linux   : f32 mono at kRate - miniaudio converts and resamples.  Its callback only copies samples into a ring buffer.
//   others  : a stub (Android, iOS / iPadOS): Open() fails, Supported() is false.  Shared code needs no #if.
//
// PITCH.  The YIN estimator (de Cheveigne & Kawahara 2002) on a 1024-sample window (64 ms at 16 kHz) every 256 samples (16 ms): the cumulative
// mean normalised difference function, the first dip under 0.15 (the absolute threshold), parabolic interpolation between lags.  It covers
// 70 Hz - 1000 Hz (a bass singer's low D2 to a soprano's C6).  A frame is VOICED when its RMS is above the noise floor and YIN's dip is clear
// (aperiodicity < 0.25).  Cost: about 1024 x 220 multiply-adds per hop - a few hundredths of one core.
//
// THREADING.  One worker thread captures (Windows) or drains the ring (miniaudio) and runs YIN; the result is published through atomics
// (relaxed values + a release sequence number), so the game thread reads it with no lock and no allocation: Read() once a frame.
// Nothing is allocated after Open().
//
// See Docs/MicInput-Example-Usage.md.
#pragma once

#include "Platform.h"
#include <atomic>
#include <cstdint>
#include <string>
#include <thread>

// One published pitch reading.
struct MicPitch
{
    float    midi = 0.0f;        // the sung note as a fractional MIDI number (0 = none / unvoiced)
    float    level = 0.0f;       // loudness 0 .. 1 (RMS mapped from -60 dBFS .. 0 dBFS)
    bool     voiced = false;     // a clear, pitched voice right now
    uint32_t seq = 0;            // rises with every analysed hop (a game can tell a fresh reading from a repeated one)
    double   time = 0.0;         // when the analysed window ENDED, on NowSeconds()'s clock (steady_clock seconds)
};

class MicInput
{
public:
    static constexpr int kRate = 16000;      // analysis rate (Hz)
    static constexpr int kWin  = 1024;       // YIN window (samples)
    static constexpr int kHop  = 256;        // samples between readings

    MicInput() = default;
    ~MicInput() { Close(); }
    MicInput(const MicInput&) = delete;
    MicInput& operator=(const MicInput&) = delete;

    static bool   Supported();               // false on platforms with no capture backend (Android, iOS)
    static double NowSeconds();              // the steady clock the readings are stamped on

    bool Open();                             // opens the default recording device and starts the worker; false = no microphone
    void Close();                            // stops the worker and releases the device (safe to call twice)
    bool IsOpen() const { return m_open.load(std::memory_order_acquire); }
    const std::wstring& DeviceName() const { return m_name; }   // the device in use (set by Open; empty when closed)

    MicPitch Read() const;                   // the latest reading (lock-free)

private:
    void Worker();
    void Analyse(const float* win);          // YIN on the newest kWin samples -> publishes one reading
    void Push(const float* x, size_t n);     // the capture side: append mono kRate samples to the analysis buffer (worker thread only)

    std::atomic<bool>     m_open{ false };
    std::atomic<bool>     m_quit{ false };
    std::thread           m_thread;
    std::wstring          m_name;
    // the published reading
    std::atomic<float>    m_midi{ 0.0f }, m_level{ 0.0f };
    std::atomic<bool>     m_voiced{ false };
    std::atomic<double>   m_time{ 0.0 };
    std::atomic<uint32_t> m_seq{ 0 };
    // the worker's sliding window (kWin samples, filled kHop at a time)
    float m_buf[kWin] = {};
    int   m_fill = 0;
    float m_diff[kWin / 2] = {};
    // the platform's capture state (opaque: see MicInput.cpp)
    void* m_impl = nullptr;
};
