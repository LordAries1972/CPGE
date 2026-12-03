#pragma once

//-------------------------------------------------------------------------------------------------
// SystemInfo.h - the ONE source of the engine's build identity and debug-information text.
//
// Every renderer back-end draws the same F2 debug overlay and bottom-right version tag, and the
// console's /about command prints the same facts.  They all come from here, so a new field only
// has to be added once.  Header-only (C++17 inline) - no project-file changes needed.
//
// Cost: SysDebugFrame() is one clock read and a few relaxed atomic stores per frame.  The text
// builders allocate only when called (overlay visible, or /about).
//-------------------------------------------------------------------------------------------------

#include "Includes.h"
#include "BuildInfo.h"

#include <atomic>
#include <chrono>
#include <cwchar>
#include <string>

// Latest frame facts.  Written by the render thread each frame; atomics keep a reader on any
// other thread safe without a lock.
inline std::atomic<float> g_sysFps { 0.0f };
inline std::atomic<int>   g_sysClientW { 0 };
inline std::atomic<int>   g_sysClientH { 0 };

// Call exactly once per rendered frame (render thread only - the counters are unsynchronised).
// Records the client size and returns the frame rate, which is re-averaged once a second.  It
// runs even while the overlay is hidden so that /about always has a current figure.
inline float SysDebugFrame(int clientW, int clientH)
{
    static auto lastTime = std::chrono::steady_clock::now();
    static int  frames   = 0;

    const auto  now     = std::chrono::steady_clock::now();
    const float elapsed = std::chrono::duration<float>(now - lastTime).count();
    ++frames;
    if (elapsed >= 1.0f)
    {
        g_sysFps.store(static_cast<float>(frames) / elapsed, std::memory_order_relaxed);
        frames   = 0;
        lastTime = now;
    }
    g_sysClientW.store(clientW, std::memory_order_relaxed);
    g_sysClientH.store(clientH, std::memory_order_relaxed);
    return g_sysFps.load(std::memory_order_relaxed);
}

// Compile date as dd-MM-YYYY (converted from __DATE__, "Mmm DD YYYY").  Built once.
inline const std::wstring& SysBuildDateW()
{
    static const std::wstring date = []() -> std::wstring {
        const char* d = __DATE__;
        const char* m = "JanFebMarAprMayJunJulAugSepOctNovDec";
        int mon = 1;
        for (int i = 0; i < 12; ++i) {
            if (d[0] == m[i * 3] && d[1] == m[i * 3 + 1] && d[2] == m[i * 3 + 2]) { mon = i + 1; break; }
        }
        const int day  = (d[4] == ' ') ? (d[5] - '0') : ((d[4] - '0') * 10 + (d[5] - '0'));
        const int year = (d[7] - '0') * 1000 + (d[8] - '0') * 100 + (d[9] - '0') * 10 + (d[10] - '0');
        wchar_t buf[16];
        std::swprintf(buf, 16, L"%02d-%02d-%04d", day, mon, year);
        return std::wstring(buf);
    }();
    return date;
}

// System version number, e.g. "v1.0.2491" (from BuildInfo.h).  Built once.
inline const std::wstring& SysVersionW()
{
    static const std::wstring version =
        L"v" + std::to_wstring(CURRENT_BUILD_VERSION) +
        L"." + std::to_wstring(CURRENT_BUILD_SUBVERSION) +
        L"." + std::to_wstring(CURRENT_BUILD);
    return version;
}

// Bottom-right version tag, e.g. "Debug DirectX 11 CPGE v1.0.2491 15-06-2026".  Built once.
inline const std::wstring& SysVersionTagW()
{
    static const std::wstring tag =
        std::wstring(BUILD_TYPE_W L" " RENDERER_NAME_W L" " GAME_NAME_W L" ") +
        SysVersionW() + L" " + SysBuildDateW();
    return tag;
}

// Version / platform / render system block that heads the debug information.  Built once.
inline const std::wstring& SysIdentityTextW()
{
    static const std::wstring text =
        std::wstring(L"Version: " GAME_NAME_W L" ") + SysVersionW() +
        L" (" BUILD_TYPE_W L" build " + SysBuildDateW() + L")" +
        L"\nPlatform: " PLATFORM_NAME_W +
        L"\nRenderer: " RENDERER_NAME_W L"\n";
    return text;
}

// The full debug-information block ('\n' separated).  The caller supplies the values that live in
// engine objects (mouse, camera, lights) so this header depends on none of them.
inline std::wstring SysDebugInfoTextW(float mouseX, float mouseY,
                                      float camX, float camY, float camZ,
                                      float yaw, float pitch, int lightCount)
{
    // Fixed stack buffer: the live values cost one formatting pass and no temporary strings.
    wchar_t live[512];
    const int written = std::swprintf(live, 512,
        L"FPS: %.2f\nMouse: x%.0f, y%.0f"
        L"\nClient Width: %d, Client Height: %d"
        L"\nCamera X: %.3f, Y: %.3f, Z: %.3f, Yaw: %.3f, Pitch: %.3f"
        L"\nGlobal Light Count: %d",
        g_sysFps.load(std::memory_order_relaxed),
        mouseX, mouseY,
        g_sysClientW.load(std::memory_order_relaxed),
        g_sysClientH.load(std::memory_order_relaxed),
        camX, camY, camZ, yaw, pitch,
        lightCount);

    std::wstring text = SysIdentityTextW();
    if (written > 0) text.append(live, static_cast<size_t>(written));
    // The closing line points to the in-game help, so it shows wherever the debug information does (the overlay and /about).
    text += L"\nHelp: Press CTRL+H for the Interactive Help System";
    return text;
}
