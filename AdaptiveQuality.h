#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <initializer_list>

// Constant-cost, allocation-free feedback from measured frame time. This learns the
// actual scene/system budget rather than guessing detail from a CPU/GPU model name.
// Frame pacing is separate: fixed qualities use the same FPS cap without adapting.
class AdaptiveQuality
{
public:
    // Pause sampling without discarding the measured fit or failed-probe cooldown.
    void Suspend() { m_ema = m_bad = m_good = 0.0f; }
    // WARM-UP: ignore the next `seconds` of frames.  A scene load, a map reload or a first-draw cache fill makes a run of frames of 0.1 - 0.24 s that are NOT the scene's steady cost; sampled, they
    // drove the detail down in 0.1 steps and the slow climb back (6 s or more per 0.05, the wait doubling after every failed probe) looked like a permanent frame-rate loss after a reload.
    void Hold(float seconds) { m_warm = (std::max)(m_warm, seconds); m_ema = m_bad = m_good = 0.0f; }

    float Update(float frameSeconds, int requestedFps, bool automatic, bool reset = false)
    {
        if (!automatic) { m_active = false; return m_detail; }
        const int fps = (std::clamp)(requestedFps, 20, 240);
        if (reset || !m_active || fps != m_fps)
        {
            // Refit after a scene/target/mode change; a heavy previous scene must not
            // leave a lighter scene at low detail behind a long failed-probe cooldown.
            m_detail = 1.0f;
            m_ema = m_bad = m_good = 0.0f;
            m_wait = 6.0f;
            m_sinceRaise = 1000.0f;
            m_probe = false;
            m_active = true;
            m_fps = fps;
            m_warm = 2.0f;                                                  // (the first couple of seconds of a new scene are loading, not rendering)
        }
        if (!std::isfinite(frameSeconds) || frameSeconds <= 0.0f || frameSeconds >= 0.25f)
        {
            // Scene loading, window drags and alt-tab are not sustainable render cost.
            m_ema = m_bad = m_good = 0.0f;
            m_warm = (std::max)(m_warm, 1.5f);                              // a hitch usually starts a run of heavy frames (a reload, a cache build): do not sample those either
            return m_detail;
        }
        if (m_warm > 0.0f) { m_warm -= frameSeconds; m_ema = m_bad = m_good = 0.0f; return m_detail; }

        const float budget = 1.0f / static_cast<float>(fps);
        // A time-based smoothing window behaves consistently at 30, 60, 90 and 120 FPS.
        const float weight = (std::min)(1.0f, frameSeconds / 0.25f);
        m_ema = m_ema <= 0.0f ? frameSeconds : m_ema + (frameSeconds - m_ema) * weight;
        m_sinceRaise += frameSeconds;
        if (m_ema > budget * 1.04f)
        {
            m_good = 0.0f;
            m_bad += frameSeconds;
            if (m_bad >= 0.3f)
            {
                m_detail = (std::max)(0.1f, m_detail - 0.1f);
                m_bad = 0.0f;
                // Penalise one failed upward probe once, rather than doubling the
                // cooldown again on each downward step during the same overload.
                if (m_probe && m_sinceRaise < 5.0f) m_wait = (std::min)(60.0f, m_wait * 2.0f);
                m_probe = false;
            }
        }
        else
        {
            m_bad = 0.0f;
            m_good += frameSeconds;
            if (m_good >= m_wait && m_detail < 1.0f)
            {
                m_detail = (std::min)(1.0f, m_detail + 0.05f);
                m_good = m_sinceRaise = 0.0f;
                m_wait = (std::max)(6.0f, m_wait * 0.8f);
                m_probe = true;
            }
        }
        return m_detail;
    }

private:
    float m_detail = 1.0f, m_ema = 0.0f, m_bad = 0.0f, m_good = 0.0f;
    float m_wait = 6.0f, m_sinceRaise = 1000.0f, m_warm = 0.0f;
    int m_fps = 0;
    bool m_active = false, m_probe = false;
};

struct AdaptiveGameOptions
{
    float detail = 1.0f, distance = 1.0f;
    int lighting = 3;
    bool shadows = true, effects = true;
};

// An opt-in extension of the existing governor, with independent fits for each
// game. Fixed storage and constant work: no file I/O, allocation or GPU rebuilds
// occur while adapting. Fits are process-local and invalidated by video changes.
class AdaptiveGameQuality
{
public:
    static uint64_t Environment(int width, int height, int renderer, int lighting,
        bool shadows, bool effects, float distance, float particles, bool vsync, bool aa, bool msaa, int samples)
    {
        uint64_t key = 1469598103934665603ull;
        for (int v : { width, height, renderer, lighting, shadows ? 1 : 0, effects ? 1 : 0,
            static_cast<int>(distance * 1000), static_cast<int>(particles * 1000),
            vsync ? 1 : 0, aa ? 1 : 0, msaa ? 1 : 0, samples })
            key = (key ^ static_cast<uint64_t>(v)) * 1099511628211ull;
        return key;
    }

    void Suspend() { m_lastGame = -1; m_sampling = false; }
    void Hold(int game, float seconds) { if (game >= 0 && game < static_cast<int>(m_profiles.size())) m_profiles[game].controller.Hold(seconds); }     // see AdaptiveQuality::Hold

    AdaptiveGameOptions Update(float seconds, int fps, int game, bool gameplay, uint64_t environment)
    {
        if (game < 0 || game >= static_cast<int>(m_profiles.size())) { Suspend(); return {}; }
        Profile& p = m_profiles[game];
        if (!p.ready || p.environment != environment || p.fps != fps) {
            p = {}; p.ready = true; p.environment = environment; p.fps = fps;
            m_sampling = false;
        }
        const bool entered = game != m_lastGame;
        m_lastGame = game;
        if (!gameplay || entered || !m_sampling) {
            // The interval immediately after a switch/resume belongs to loading
            // or the menu, not to the game whose fit is about to be sampled.
            p.controller.Suspend(); p.slowFrames = 0; m_sampling = gameplay;
            return p.options;
        }
        if (!std::isfinite(seconds) || seconds <= 0 || seconds > 2.0f) {
            p.controller.Suspend(); p.slowFrames = 0; return p.options;
        }
        if (seconds >= 0.25f) {
            // An isolated hitch is excluded, but repeated 4-FPS gameplay must
            // still reduce cost instead of being excluded forever as loading.
            if (++p.slowFrames < 3) { p.controller.Suspend(); return p.options; }
            p.slowFrames = 3; seconds = 0.2f;
        } else p.slowFrames = 0;
        p.options.detail = p.controller.Update(seconds, fps, true);
        static constexpr float thresholds[3] = { 0.8f, 0.55f, 0.3f };
        if (p.tier < 3 && p.options.detail < thresholds[p.tier]) ++p.tier;
        else if (p.tier > 0 && p.options.detail > thresholds[p.tier - 1] + 0.15f) --p.tier;
        static constexpr float distances[4] = { 1.0f, 0.85f, 0.7f, 0.5f };
        p.options.distance = distances[p.tier];
        p.options.lighting = 3 - p.tier;
        p.options.shadows = p.tier < 2;
        p.options.effects = p.tier < 3;
        return p.options;
    }

private:
    struct Profile
    {
        AdaptiveQuality controller;
        AdaptiveGameOptions options;
        uint64_t environment = 0;
        int fps = 0, tier = 0, slowFrames = 0;
        bool ready = false;
    };
    std::array<Profile, 128> m_profiles{};      // indexed by scene id: must cover every one (MyHighScores::kMaxGames is 68)
    int m_lastGame = -1;
    bool m_sampling = false;
};
