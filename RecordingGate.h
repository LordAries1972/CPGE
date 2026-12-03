#pragma once

#include <algorithm>
#include <atomic>
#include "Platform.h"

// -------------------------------------------------------------------------------------------------
// RecordingGate.h — 60 fps gate for video recording (METAL_DESIGN.md §8, 2 Dec 2026).
//
// Shared, platform-neutral, backend-independent: the same gate covers every renderer
// (DX11 / DX12 / OpenGL / Vulkan / Metal) and both recorder instances
// (screenRecorder and gameplayRecorder).  It is deliberately independent of backend
// availability — on Apple there is no recording backend at this HEAD
// (StartRecording returns false via the no-backend fallback), but the gate code
// still compiles and runs there, so a future Apple backend is gated from birth.
//
// Principle: recording yields; the game never drops a frame for the encoder.
// The gate consumes the smoothed per-frame delta the render frames already
// compute (DeltaTimeSmoothing, 8-frame weighted average) — it invents no new
// measurement.  Budget = 1 / vectorTargetFps (default 60 -> 16.67 ms); the gate
// follows the configured target, it never hard-codes 60.
//
//   Start rule: recording may start only if the smoothed frame time WITHOUT
//               recording has been <= budget x 0.85 (~14.2 ms at 60 fps)
//               sustained for 1.0 s.  The 15% is the recording reserve
//               (readback + conversion + encode headroom).
//   Stop rule:  while recording, if the smoothed frame time exceeds
//               budget x 1.04 sustained for 0.3 s — the same 1.04 / 0.3 s
//               thresholds AdaptiveQuality uses, so the two systems agree on
//               what "over budget" means — recording stops: one
//               StopRecording() (file finalised normally, a valid .mp4),
//               one-shot log, menu label flips back to START RECORDING.
//
// Threading: the render thread calls Update() once per frame (one atomic store
// per published value, no lock, no allocation).  The main thread reads
// CanStartRecording() for the HOME / menu start check and consumes
// ConsumeStateChanged() to refresh the menu label after a gate stop on the
// render thread.  The CaptureFrame call sites consume a latched stop request
// via ConsumeStopRequest() and perform the StopRecording() themselves.
// Accumulators live in Update() and are touched by the render thread only;
// the published state is atomic so any thread may read it.
// -------------------------------------------------------------------------------------------------
namespace RecordingGate
{
    // MOBILE / APPLE ONLY.  The 60 fps gate and the "Enable Recording" master switch exist to protect phones, tablets and Apple GPUs.  On a computer
    // (Windows / Linux) they are switched OFF: HOME always starts / stops the recorder, a recording is never refused for a slow frame, and it is never
    // stopped mid-way by the gate - exactly the behaviour before the Metal merge.  Every caller tests this one constant.
    #if defined(PLATFORM_ANDROID) || defined(PLATFORM_MACOS) || defined(PLATFORM_IOS)
        inline constexpr bool kMobileRecordingLimits = true;
    #else
        inline constexpr bool kMobileRecordingLimits = false;
    #endif

    // Named constants — tuned after measurement on device, not magic numbers
    // in the call sites.  (Daniel, 2 Dec 2026: the 15% reserve and the
    // 1.0 s / 0.3 s timings are starting values, to confirm or tune later.)
    inline constexpr float kStartReserveFactor   = 0.85f;   // 15% recording reserve on the start rule
    inline constexpr float kStopOverBudgetFactor = 1.04f;   // over-budget factor — matches AdaptiveQuality
    inline constexpr float kStartSustainSeconds  = 1.0f;    // start rule must hold this long
    inline constexpr float kStopSustainSeconds   = 0.3f;    // stop rule must hold this long

    // Frame budget in seconds for the configured target fps.
    inline float FrameBudgetSeconds(int targetFps)
    {
        const int fps = std::clamp(targetFps, 20, 240);
        return 1.0f / static_cast<float>(fps);
    }

    // Latest smoothed frame time (seconds), published once per frame by the
    // render thread.  0.0 until the first frame has been published.
    inline std::atomic<float> g_smoothedFrameSeconds{ 0.0f };

    // Start rule currently satisfied (smoothed frame time within the reserve
    // for the sustain period).  Read by the main thread and the menu.
    inline std::atomic<bool> g_canStart{ false };

    // Latched by the render thread when the stop rule trips; consumed once by
    // the CaptureFrame call site, which performs the StopRecording().
    inline std::atomic<bool> g_stopRequested{ false };

    // Set whenever recording state changed on the render thread (gate stop);
    // consumed by the main loop so it can refresh the menu label.  The render
    // thread never touches GUI state itself.
    inline std::atomic<bool> g_stateChanged{ false };

    // Render thread, once per frame, with the frame's smoothed delta and the
    // configured target fps.  `isRecording` is true while either recorder is
    // running.  Maintains the start/stop sustain accumulators and publishes
    // the gate state above.
    inline void Update(float smoothedSeconds, int targetFps, bool isRecording)
    {
        g_smoothedFrameSeconds.store(smoothedSeconds, std::memory_order_relaxed);
        if (!kMobileRecordingLimits)                                           // a computer: never gate - starting is always allowed, nothing is ever stopped
        {
            g_canStart.store(true, std::memory_order_relaxed);
            g_stopRequested.store(false, std::memory_order_relaxed);
            return;
        }

        const float budget = FrameBudgetSeconds(targetFps);

        // Time the smoothed frame time has continuously held within the
        // start reserve (sustained 1.0 s = start allowed).  A single slow
        // frame resets the run — the reserve must be real, not averaged in.
        static float goodSeconds = 0.0f;
        if (smoothedSeconds <= budget * kStartReserveFactor)
            goodSeconds += smoothedSeconds;
        else
            goodSeconds = 0.0f;
        g_canStart.store(goodSeconds >= kStartSustainSeconds, std::memory_order_relaxed);

        // Time the smoothed frame time has continuously exceeded the stop
        // budget while recording (sustained 0.3 s = stop).  Not recording:
        // reset and clear any latched request.
        static float badSeconds = 0.0f;
        if (isRecording)
        {
            if (smoothedSeconds > budget * kStopOverBudgetFactor)
            {
                badSeconds += smoothedSeconds;
                if (badSeconds >= kStopSustainSeconds)
                {
                    g_stopRequested.store(true, std::memory_order_relaxed);
                    g_stateChanged.store(true, std::memory_order_relaxed);
                }
            }
            else
            {
                badSeconds = 0.0f;
            }
        }
        else
        {
            badSeconds = 0.0f;
            g_stopRequested.store(false, std::memory_order_relaxed);
        }
    }

    // Main thread / menu: may a recording start now?  False until 1.0 s of
    // in-budget frames have been observed (so also false before the first
    // frame, and while a recording is already running at full cost).
    inline bool CanStartRecording()
    {
        if (!kMobileRecordingLimits) return true;                              // computers: always (also before the first frame is published)
        return g_canStart.load(std::memory_order_relaxed);
    }

    // CaptureFrame call site (render thread): consume a latched stop request.
    // Returns true at most once per trip — the site stops the recorder(s),
    // logs once, and skips the capture for that frame.
    inline bool ConsumeStopRequest()
    {
        if (!kMobileRecordingLimits) return false;                             // computers: the gate never stops a recording
        return g_stopRequested.exchange(false, std::memory_order_relaxed);
    }

    // Main loop: consume the "recording state changed on the render thread"
    // flag (gate stop) so the menu label can be refreshed.
    inline bool ConsumeStateChanged()
    {
        return g_stateChanged.exchange(false, std::memory_order_relaxed);
    }
}
