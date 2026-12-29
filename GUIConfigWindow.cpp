
#include "Includes.h"
#if defined(PLATFORM_WINDOWS)
    #include <shellapi.h>
#endif
#if !defined(PLATFORM_WINDOWS)
    #include <cwchar>   // swprintf on Linux
    #include <unistd.h>   // fork / execl / sleep (SpawnRelaunchForConfiguredRenderer)
    #include <sys/types.h>  // pid_t
#endif
#if defined(PLATFORM_LINUX)
    // X11 display-size query for ScanDisplayModes() below (KeyCode dance:
    // X11's KeyCode typedef collides with the engine's enum class KeyCode).
    #define KeyCode X11KeyCode
    #include <X11/Xlib.h>
    #undef KeyCode
#endif
#include <thread>
#include <atomic>                                                                // Render Angle confirm countdown state
#include <chrono>

#include "FXManager.h"
#include "ThreadManager.h"
#include "SoundManager.h"
#include "GUIManager.h"
#include "RenderAngle.h"                                                        // Video tab "Render Angle" row
#include "WinSystem.h"
#include "Debug.h"
#include "Configuration.h"
#include "translate.h"
#include "SingleInstance.h"

extern std::shared_ptr<Renderer> renderer;
extern SoundManager soundManager;
extern FXManager fxManager;
extern ThreadManager threadManager;
extern HWND hwnd;

// Forward-declared in main.cpp (no longer static)
#if defined(PLATFORM_WINDOWS)
    void ApplySystemMasterVolume(int vol64);
#endif

#if defined(PLATFORM_ANDROID)
    #include "AndroidApp.h"        // GetDisplayModes
#endif

// ---------------------------------------------------------------------------
// Display mode enumeration helpers
// ---------------------------------------------------------------------------
struct DispMode { int w, h, hz; };

static std::vector<DispMode> ScanDisplayModes()
{
    std::vector<DispMode> out;
#if defined(PLATFORM_WINDOWS)
    DEVMODEW dm{};
    dm.dmSize = sizeof(dm);
    for (DWORD i = 0; EnumDisplaySettingsW(nullptr, i, &dm); ++i) {
        if (dm.dmBitsPerPel != 32) continue;
        // Minimum supported resolution is 800x600
        if ((int)dm.dmPelsWidth < 800 || (int)dm.dmPelsHeight < 600) continue;
        DispMode m{ (int)dm.dmPelsWidth, (int)dm.dmPelsHeight, (int)dm.dmDisplayFrequency };
        bool dup = false;
        for (auto& e : out) if (e.w == m.w && e.h == m.h && e.hz == m.hz) { dup = true; break; }
        if (!dup) out.push_back(m);
    }
#elif defined(PLATFORM_LINUX)
    // Linux: no EnumDisplaySettings — report the primary X11 display's
    // current resolution as the single available mode (a full RandR mode
    // enumeration is Phase B polish; the config window only needs one valid
    // entry to offer the current resolution).
    Display* display = XOpenDisplay(nullptr);
    if (display)
    {
        const int screen = DefaultScreen(display);
        const int w = DisplayWidth(display, screen);
        const int h = DisplayHeight(display, screen);
        XCloseDisplay(display);
        if (w >= 800 && h >= 600)
            out.push_back(DispMode{ w, h, 60 });
    }
#elif defined(PLATFORM_ANDROID)
    // The phone's own modes, as the system reports them.
    for (const AndroidApp::DisplayModeInfo& m : AndroidApp::GetDisplayModes())
    {
        bool dup = false;
        for (auto& e : out) if (e.w == m.width && e.h == m.height && e.hz == m.refreshHz) { dup = true; break; }
        if (!dup) out.push_back(DispMode{ m.width, m.height, m.refreshHz });
    }
    if (out.empty())
        out.push_back(DispMode{ config.myConfig.resolutionWidth, config.myConfig.resolutionHeight, 60 });
#else
    if (out.empty())
    {
        // Headless / no X server (or a platform with no display query):
        // fall back to the configured resolution so the config window
        // still has one valid entry.
        out.push_back(DispMode{ config.myConfig.resolutionWidth,
                                config.myConfig.resolutionHeight, 60 });
    }
#endif
#if !defined(PLATFORM_ANDROID)
    // The default 1152 x 864 is always on offer, so the slider shows it even where the display does not enumerate it.
    if (std::none_of(out.begin(), out.end(), [](const DispMode& m) { return m.w == 1152 && m.h == 864; }))
        out.push_back(DispMode{ 1152, 864, 60 });
#endif
    // Sort: largest resolution first, then highest refresh rate
    std::sort(out.begin(), out.end(), [](const DispMode& a, const DispMode& b) {
        if (a.w != b.w) return a.w > b.w;
        if (a.h != b.h) return a.h > b.h;
        return a.hz > b.hz;
    });
    return out;
}

static std::vector<std::pair<int,int>> UniqueResolutions(const std::vector<DispMode>& modes)
{
    std::vector<std::pair<int,int>> res;
    for (auto& m : modes) {
        bool dup = false;
        for (auto& r : res) if (r.first == m.w && r.second == m.h) { dup = true; break; }
        if (!dup) res.push_back({ m.w, m.h });
    }
    return res;
}

static std::vector<int> RatesFor(const std::vector<DispMode>& modes, int w, int h)
{
    std::vector<int> rates;
    for (auto& m : modes) {
        if (m.w != w || m.h != h) continue;
        bool dup = false;
        for (int r : rates) if (r == m.hz) { dup = true; break; }
        if (!dup) rates.push_back(m.hz);
    }
    std::sort(rates.begin(), rates.end(), std::greater<int>());
    return rates;
}

static int AspGcd(int a, int b) { return b ? AspGcd(b, a % b) : a; }
static std::wstring AspRatioName(int w, int h) {
    int g = AspGcd(w, h);
    return std::to_wstring(w / g) + L":" + std::to_wstring(h / g);
}

// Display mode name strings — file scope so lambdas need no capture
static const wchar_t* const DISP_MODE_NAMES[3] = {
    L"Windowed", L"Borderless", L"Full Screen"
};

// Available-renderer list.
// Windows always shows all four so the user can select the preferred executable
// (DX / OpenGL / Vulkan) regardless of which backend is currently compiled in.
// Linux/Android: only compiled-in backends are shown; slider hidden when count == 1.
struct RendererEntry { int type; const wchar_t* name; };
#if defined(PLATFORM_WINDOWS)
    static const RendererEntry AVAILABLE_RENDERERS[] = {
        { 0, L"DirectX 11" },
        { 1, L"DirectX 12" },
        { 2, L"OpenGL"     },
        { 3, L"Vulkan"     },
    };
#else
    static const RendererEntry AVAILABLE_RENDERERS[] = {
        #if defined(PLATFORM_LINUX) || defined(PLATFORM_ANDROID)
            { 0, L"OpenGL" },
            { 1, L"Vulkan" },
        #elif defined(PLATFORM_APPLE) || defined(PLATFORM_IOS)
            { 0, L"OpenGL" },
        #else
            #error "AVAILABLE_RENDERERS is not defined for this platform"
        #endif
    };
#endif

static constexpr int RENDERER_COUNT =
    (int)(sizeof(AVAILABLE_RENDERERS) / sizeof(AVAILABLE_RENDERERS[0]));

#if defined(PLATFORM_WINDOWS)
// ---------------------------------------------------------------------------
// Relaunch after a video-settings restart.
//
// Every renderer is its own executable (DX{GAME_NAME}.exe, DX12{GAME_NAME}.exe, OpenGL{GAME_NAME}.exe,
// Vulkan{GAME_NAME}.exe - see CMakeLists.txt), so the exe to start is chosen from the SAVED rendererType,
// not from the running module.  The relaunch must be started BEFORE WM_CLOSE is posted: a detached thread
// inside this process dies with it, which is why the old "sleep 300 ms then ShellExecute" never ran.
// A hidden cmd.exe is the survivor: it waits ~3 s (lets this process finish shutting down and release its
// window / config file), then starts the target exe in its own folder.
// Falls back to the running exe if the chosen renderer's exe is not next to it.
// ---------------------------------------------------------------------------
static void SpawnRelaunchForConfiguredRenderer()
{
    wchar_t self[MAX_PATH] = {};
    if (!GetModuleFileNameW(NULL, self, MAX_PATH)) return;

    std::wstring dir(self);
    const size_t slash = dir.find_last_of(L"\\/");
    dir = (slash == std::wstring::npos) ? L"." : dir.substr(0, slash);

    static const wchar_t* const kPrefix[4] = { L"DX", L"DX12", L"OpenGL", L"Vulkan" };
    const int type = std::clamp(config.myConfig.rendererType, 0, 3);
    // Built from GAME_NAME (Includes.h) so the name follows the project: {renderer prefix}{GAME_NAME}.exe
    std::wstring target = dir + L"\\" + kPrefix[type] + L"" GAME_NAME + L".exe";
    if (GetFileAttributesW(target.c_str()) == INVALID_FILE_ATTRIBUTES) {
        debug.logDebugMessage(LogLevel::LOG_WARNING,
            L"[GUIConfigWindow] Relaunch: %s not found - restarting the current executable instead.", target.c_str());
        target = self;
    }

    // cmd /S /C "<ping delay> & start "" /D "<dir>" "<exe>""   (/S: strip exactly the outer quotes)
    std::wstring cmdLine = L"cmd.exe /S /C \"ping -n 4 127.0.0.1 >nul & start \"\" /D \"" + dir + L"\" \"" + target + L"\"\"";
    std::vector<wchar_t> buf(cmdLine.begin(), cmdLine.end());
    buf.push_back(L'\0');
    CpgeSingleInstance::Release();      // the new instance must find the single-instance lock free

    STARTUPINFOW si = {};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi = {};
    if (CreateProcessW(NULL, buf.data(), NULL, NULL, FALSE,
                       CREATE_NO_WINDOW | DETACHED_PROCESS | CREATE_NEW_PROCESS_GROUP,
                       NULL, dir.c_str(), &si, &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    } else {
        debug.logDebugMessage(LogLevel::LOG_ERROR,
            L"[GUIConfigWindow] Relaunch: CreateProcess failed (error %lu).", GetLastError());
    }
}

#elif defined(PLATFORM_LINUX)
// ---------------------------------------------------------------------------
// Relaunch after a video-settings restart (Linux version of the Windows
// function above).
//
// Every renderer is its own executable (OpenGLCPGE / VulkanCPGE — same
// folder, no .exe suffix), so the binary to start is chosen from the SAVED
// rendererType, not from the running module. The relaunch must be started
// BEFORE this process quits: fork, and in the child wait ~3 s (lets this
// process finish shutting down and release its window / config file), then
// exec the target binary. Falls back to the running exe if the chosen
// renderer's binary is not next to it. The child is orphaned when this
// process exits, so init reaps it — no zombie.
// ---------------------------------------------------------------------------
static void SpawnRelaunchForConfiguredRenderer()
{
    std::error_code ec;
    std::filesystem::path self = std::filesystem::read_symlink("/proc/self/exe", ec);
    if (ec)
    {
        debug.logLevelMessage(LogLevel::LOG_WARNING,
            L"[GUIConfigWindow] Relaunch: cannot resolve /proc/self/exe - restart the game manually.");
        return;
    }
    std::filesystem::path dir = self.parent_path();
    static const char* const kPrefix[4] = { "DX", "DX12", "OpenGL", "Vulkan" };
    const int type = std::clamp(config.myConfig.rendererType, 0, 3);
    // Same concatenation as Windows ({prefix}{GAME_NAME}) but no .exe suffix.
    std::filesystem::path target = dir / (std::string(kPrefix[type]) + GAME_NAME);
    if (!std::filesystem::exists(target))
    {
        debug.logLevelMessage(LogLevel::LOG_WARNING,
            L"[GUIConfigWindow] Relaunch: target binary not found - restarting the current executable instead.");
        target = self;
    }
    // Compute the narrow path BEFORE fork: only async-signal-safe calls
    // (sleep/execl/_exit) may run in the forked child of a multithreaded process.
    std::string targetStr = target.string();

    CpgeSingleInstance::Release();      // the new instance must find the single-instance lock free (and the child must not inherit it)
    const pid_t pid = fork();
    if (pid < 0)
    {
        debug.logLevelMessage(LogLevel::LOG_ERROR,
            L"[GUIConfigWindow] Relaunch: fork failed - restart the game manually.");
        return;
    }
    if (pid == 0)
    {
        sleep(3);
        execl(targetStr.c_str(), targetStr.c_str(), static_cast<char*>(nullptr));
        _exit(1);  // exec failed
    }
    // Parent: returns immediately; the quit path below closes this process.
}

#elif defined(PLATFORM_ANDROID)
// ---------------------------------------------------------------------------
// Relaunch after a video-settings restart (Android: no-op).
//
// Android has no per-renderer executable to relaunch — the game runs inside
// a single APK/activity — so there is nothing to spawn. The call sites
// invoke this unconditionally, so the no-op keeps the Android build linking.
// ---------------------------------------------------------------------------
static void SpawnRelaunchForConfiguredRenderer()
{
    debug.logLevelMessage(LogLevel::LOG_WARNING,
        L"[GUIConfigWindow] Relaunch: not supported on Android - restart the game manually.");
}
#endif

// ---------------------------------------------------------------------------
// RenderAngleResetAndRestart - the way back from a rotated display (Render Angle 90 / 180 / 270).
// Sets the angle to 0 (normal), saves GameConfig.cfg and restarts the program exactly like the
// "Restart Game" button (a fresh process picks the angle up when its renderer starts).  Used by the
// "Reset Angle" button in the configuration window (shown only while an angle is in use) and by the
// emergency key Ctrl+Shift+Alt+0 in main.cpp, which works even when the mouse cannot reach the button.
// ---------------------------------------------------------------------------
void RenderAngleResetAndRestart()
{
    config.myConfig.renderAngle = 0;
    config.saveConfig();
    SpawnRelaunchForConfiguredRenderer();                                       // BEFORE closing: it must outlive this process
    threadManager.threadVars.bIsShuttingDown.store(true);
#if defined(PLATFORM_WINDOWS)
    PostMessage(hwnd, WM_CLOSE, 0, 0);
#else
    g_cpgeQuitRequested.store(true);                                            // Linux / macOS: the main loop exits on the quit flag
#endif
}

// ---------------------------------------------------------------------------
// FullResetAndRestart - Ctrl+Shift+Alt+R (main-gaming-funcs.cpp): a complete reset.  The current settings are saved, a delayed relaunch of the
// configured renderer's executable is started (it waits until this process has finished, so the single-instance lock, window and config file are
// free), and then the normal shutdown path runs - the same one the window's close button takes - which releases every resource (threads, audio,
// renderer, GPU objects, files).  The new process starts again from the very entry point (main / WinMain) of the platform.
// ---------------------------------------------------------------------------
void FullResetAndRestart()
{
    config.saveConfig();
    SpawnRelaunchForConfiguredRenderer();                                       // BEFORE closing: it must outlive this process
    threadManager.threadVars.bIsShuttingDown.store(true);
#if defined(PLATFORM_WINDOWS)
    PostMessage(hwnd, WM_CLOSE, 0, 0);
#else
    g_cpgeQuitRequested.store(true);                                            // Linux / macOS: the main loop exits on the quit flag
#endif
}

// ---------------------------------------------------------------------------
// Render Angle CONFIRMATION (Video tab).  A new angle is applied at once; the user then has 5 s to look at it undisturbed, after which a
// 30 s countdown asks "Keep this angle?" (Keep / Revert, in the row under the slider).  No answer = the last confirmed angle comes back,
// like a desktop display-settings change, so a picture that cannot be read or used always recovers by itself.
//   phase 0 = nothing pending, 1 = new angle showing (5 s look), 2 = waiting for Keep / Revert (30 s).
// Written by the slider / buttons (GUI input thread) and timed by the window's onCustomRender (render thread): atomics only.
// ---------------------------------------------------------------------------
struct CfgAnglePreview
{
    std::atomic<int>       phase{ 0 };
    std::atomic<int>       confirmed{ 0 };                                      // the angle that is kept if the user does not confirm
    std::atomic<long long> t0Ms{ 0 };                                           // when the current phase began
};
static constexpr long long kCfgAngleLookMs    = 5000;                           // look at the new angle undisturbed
static constexpr long long kCfgAngleConfirmMs = 30000;                          // then confirm within this, or it reverts
static long long CfgNowMs()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// ---------------------------------------------------------------------------
// Local formatting helpers
// ---------------------------------------------------------------------------
static std::wstring CfgFmtFloat(long double val, int dec = 4)
{
    wchar_t buf[64];
#if defined(PLATFORM_WINDOWS)
    swprintf_s(buf, 64, L"%.*f", dec, (double)val);
#else
    swprintf(buf, 64, L"%.*f", dec, (double)val);
#endif
    return buf;
}
static std::wstring CfgFmtInt(int val) { return std::to_wstring(val); }

// ---------------------------------------------------------------------------
// CreateConfigWindow
//
// Architecture:
//   - revertCfg  : snapshot of config.myConfig taken at window-open time.
//                  Restored when the user presses Close or X (cancel).
//   - config.myConfig is modified DIRECTLY by all controls.
//   - Audio changes call config.applyLive() immediately (fires the callback
//     registered in main.cpp which pushes values to soundManager, xmPlayer,
//     ttsManager, screenRecorder, ApplySystemMasterVolume).
//   - Game Play changes update config.myConfig in-place; camera / game code
//     reads config.myConfig live so they take effect next frame.
//   - Video changes set needsVideoRestart = true.  On Save, a 10-second
//     restart-notification window is shown; the game restarts automatically
//     unless the user clicks "Cancel Restart".
//
// Layout (screen pixels, window centered on screen):
//   WW = 620, WH = 480  (centered horizontally and vertically)
//   TitleBar      : (WX, WY)          620 x 28  (full width — no close-X)
//   Tab buttons   : (WX, WY+28)       124 x 26 each, 5 tabs
//   Bevel content : (WX, WY+54)       620 x 370
//   Bottom buttons: (WX+10, WY+432)
//
// Control id prefixes:
//   tbn0..tbn3  -> tab nav buttons
//   t0_*        -> Game Play
//   t1_*        -> Audio
//   t2_*        -> Video
//   t3_*        -> Controls
// ---------------------------------------------------------------------------

// The options window's page tabs.  The buttons and the underline of the selected one are both laid out from this one number.
static constexpr int kCfgTabCount = 4;

void GUIManager::CreateConfigWindow()
{
    const std::string WIN_NAME = "ConfigWindow";

    if (GetWindow(WIN_NAME)) return;

    if (!myRenderer) {
        debug.logDebugMessage(LogLevel::LOG_ERROR, L"CreateConfigWindow - myRenderer is null");
        return;
    }

#if defined(__USE_DIRECTX_12__)
    const float WW = 620.0f, WH = 466.0f;   // +10 from 456 per user spec
#else
    const float WW = 620.0f, WH = 476.0f;   // −4 from original 480 per user spec
#endif
    const float WX = (static_cast<float>(myRenderer->iOrigWidth)  - WW) / 2.0f;
    const float WY = (static_cast<float>(myRenderer->iOrigHeight) - WH) / 2.0f;

    CreateMyWindow(WIN_NAME, GUIWindowType::Vector,
        Vector2(WX, WY), Vector2(WW, WH),
        MyColor(0, 0, 0, 220),   // semi-opaque: was 128 (50% transparent), raised so 3D scene doesn't bleed through
        int(BlitObj2DIndexType::NONE));

    auto configWindow = GetWindow(WIN_NAME);
    if (!configWindow) return;

    // Hide during setup: the render thread snapshot-builds every frame and could
    // pick up this window before AddControl finishes, causing a race on the controls
    // vector (reallocation while iterating = dangling iterator → "string too long").
    configWindow->isVisible = false;
    configWindow->isModal = true;

    std::weak_ptr<GUIWindow> weakWin = configWindow;

    // -----------------------------------------------------------------------
    // Snapshot for revert-on-cancel
    // -----------------------------------------------------------------------
    auto revertCfg       = std::make_shared<MyConfig>(config.myConfig);
    auto needsVideoRestart = std::make_shared<bool>(false);
    auto actTab          = std::make_shared<int>(0);

    // -----------------------------------------------------------------------
    // Per-tab scroll infrastructure
    // ROW = 32, CONT_H = 370, top padding = 10
    // (*tabContentH)[i] = 10 + numRows[i] * 32  (total virtual content height)
    // -----------------------------------------------------------------------
    const float CFG_SCROLL_W = 18.0f;   // scrollbar width in pixels
    // The Video tab is divided into titled GROUPS (see addSep): every group adds one title row (ROW) and, except the first, a small gap (kSepGap) above it.
    const float kSepGap = 6.0f;
    // RAISE kVideoRows WITH EVERY NEW VIDEO ROW: it sets how far the tab scrolls, so rows past it exist but can never be scrolled into view
    // (Horiz / Vert Interleave, rows 46 and 47, were unreachable until this was raised from 45).
    // +1 for "Render Angle" (desktop builds only; on mobile the extra row just leaves a little blank space at the end of the scroll).
    constexpr int kVideoRows = 49, kVideoGroups = 10;      // (+1: the Render Angle confirm row)
    // Starting estimates only: once every tab is built, MeasureTabContent (below, before the scrollbar callbacks) raises each one to the
    // real bottom of that tab's last control, so a row added without updating these counts can never be scrolled out of reach again.
    auto tabContentH = std::make_shared<std::array<float, 5>>(std::array<float, 5>{
        10.0f + 8.0f  * 32.0f,   // Tab 0: Game Play - debug, 4 AI rows, Enable Recording, Auto Fire, Language, Demo Length (8)
        10.0f + 8.0f  * 32.0f,   // Tab 1: 4 vols + music + TTS + TTSvol + mic (8)
        10.0f + kVideoRows * 32.0f + kVideoGroups * 32.0f + (kVideoGroups - 1) * kSepGap + 4.0f,   // Tab 2: 47 option rows + 10 group title rows + the gaps between the groups
        10.0f + 6.0f  * 32.0f,   // Tab 3: zoom/move/maxP/minP/joystick/joystick-rot (6)
        10.0f + 6.0f  * 32.0f,   // Tab 4: placeholder
    });
    auto tabScrollY = std::make_shared<std::array<float, 5>>();
    tabScrollY->fill(0.0f);

    // Tracks the last time the scrollbar was clicked/dragged so the thumb flashes gold
    auto lastScrollClick = std::make_shared<std::atomic<uint64_t>>(0);

    // Scroll the active tab by `delta` pixels (positive = scroll down / content moves up).
    // After shifting, controls that have left the content area are hidden so they
    // don't bleed over the tab buttons or bottom bar.
    auto setTabScroll = [weakWin, actTab, tabScrollY, tabContentH](float delta) {
        constexpr float kVisH    = 370.0f;   // CONT_H
        int   t    = *actTab;
        float maxS = std::max(0.0f, (*tabContentH)[t] - kVisH);
        float nv   = std::clamp((*tabScrollY)[t] + delta, 0.0f, maxS);
        float shift = nv - (*tabScrollY)[t];
        if (std::abs(shift) < 0.5f) return;
        (*tabScrollY)[t] = nv;
        if (auto w = weakWin.lock()) {
            // Re-read the live window position: dragging changes the screen
            // coordinates, while the original centered WY is only a startup
            // value.
            const float contTop = w->position.y + TITLEBAR_HEIGHT + 26.0f;
            for (auto& c : w->controls)
                if (c.id.size() >= 3 && c.id[0] == 't' &&
                    (c.id[1] - '0') == t && c.id[2] == '_') {
                    c.position.y -= shift;
                    // Pre-cull only if COMPLETELY outside the content area.
                    // Partially-overlapping controls are handled by the renderer's
                    // PushClipRect (D2D / glScissor) for pixel-accurate clipping.
                    c.isVisible = !((c.position.y + c.size.y <= contTop) ||
                                    (c.position.y >= contTop + kVisH));
                }
        }
    };

    // -----------------------------------------------------------------------
    // Display mode data (Video tab)
    // -----------------------------------------------------------------------
    auto allModes  = std::make_shared<std::vector<DispMode>>(ScanDisplayModes());
    auto uniqueRes = std::make_shared<std::vector<std::pair<int,int>>>(UniqueResolutions(*allModes));

    // Find starting resolution index
    int startResIdx = 0;
    for (int i = 0; i < (int)uniqueRes->size(); ++i) {
        if ((*uniqueRes)[i].first  == config.myConfig.resolutionWidth &&
            (*uniqueRes)[i].second == config.myConfig.resolutionHeight) {
            startResIdx = i; break;
        }
    }
    auto resIdx = std::make_shared<int>(startResIdx);

    // Find starting refresh rate list + index
    auto startRates = uniqueRes->empty()
        ? std::vector<int>{}
        : RatesFor(*allModes, (*uniqueRes)[startResIdx].first, (*uniqueRes)[startResIdx].second);
    int startRateIdx = 0;
    for (int i = 0; i < (int)startRates.size(); ++i) {
        if (startRates[i] == config.myConfig.refreshRate) { startRateIdx = i; break; }
    }
    auto rateVec = std::make_shared<std::vector<int>>(startRates);
    auto rateIdx = std::make_shared<int>(startRateIdx);

    // Unique aspect ratios available from the scanned display
    struct AspRatio { float value; std::wstring name; };
    auto aspRatios = std::make_shared<std::vector<AspRatio>>();
    {
        for (auto& m : *allModes) {
            float r = (float)m.w / (float)m.h;
            bool dup = false;
            for (auto& a : *aspRatios) if (std::abs(a.value - r) < 0.005f) { dup = true; break; }
            if (!dup) aspRatios->push_back({ r, AspRatioName(m.w, m.h) });
        }
        std::sort(aspRatios->begin(), aspRatios->end(),
            [](const AspRatio& a, const AspRatio& b) { return a.value < b.value; });
    }
    int startAspIdx = 0;
    {
        float curAsp = (float)config.myConfig.aspectRatio;
        for (int i = 0; i < (int)aspRatios->size(); ++i)
            if (std::abs((*aspRatios)[i].value - curAsp) < 0.005f) { startAspIdx = i; break; }
    }
    auto aspIdx = std::make_shared<int>(startAspIdx);

    // -----------------------------------------------------------------------
    // Tab switching — show/hide t{n}_* controls, re-colour tab buttons
    // -----------------------------------------------------------------------
    auto doSwitchTab = [weakWin, actTab, tabScrollY](int t) {
        // Restore outgoing tab's Y positions and visibility before the main
        // show/hide loop runs; clipped controls must be un-hidden first so
        // the main loop can set their final isVisible state correctly.
        int oldTab   = *actTab;
        float oldScr = (*tabScrollY)[oldTab];
        if (std::abs(oldScr) > 0.5f) {
            (*tabScrollY)[oldTab] = 0.0f;
            if (auto w = weakWin.lock())
                for (auto& c : w->controls)
                    if (c.id.size() >= 3 && c.id[0] == 't' &&
                        (c.id[1] - '0') == oldTab && c.id[2] == '_') {
                        c.position.y += oldScr;   // un-scroll
                        c.isVisible   = true;      // un-clip; main loop sets final state
                    }
        }
        *actTab = t;
        if (auto w = weakWin.lock()) {
            for (auto& c : w->controls) {
                if (c.id.size() >= 3 && c.id[0] == 't' &&
                    std::isdigit((unsigned char)c.id[1]) && c.id[2] == '_')
                    c.isVisible = (c.id[1] - '0' == t);

                if (c.id.size() == 4 && c.id[0] == 't' && c.id[1] == 'b' &&
                    c.id[2] == 'n' && std::isdigit((unsigned char)c.id[3]))
                    c.txtColor = (c.id[3] - '0' == t)
                        ? MyColor(255, 220, 0, 255)
                        : MyColor(150, 150, 150, 255);
            }
        }
    };

    // -----------------------------------------------------------------------
    // Control-builder lambdas
    // -----------------------------------------------------------------------
    // All row types share one label column width so every second column
    // (readout / toggle / info value) is left-aligned across ALL tabs.
    //
    // Column map (screen coords, window at x=25):
    //   Col 0  label    :  35 .. 235   (LBL_W  = 200)
    //   Col 1  readout  : 240 .. 325   (SLR_VAL_W = 85)
    //   Col 2  track    : 348 .. 715   (SLR_W  = 367; extra breathing room)
    const float LBL_W     = 200.0f;   // label column — same for ALL row types
    const float SLR_VAL_W = 85.0f;    // readout column
    const float ROW_H     = 26.0f;
    // OpenGL GDI text is slightly wider than DWrite; reduce label/value font size so
    // value text (e.g. "Full Screen", "DirectX 11") is not cut off in its column.
#if defined(__USE_OPENGL__)
    constexpr float LBL_FS = 11.0f;
#else
    constexpr float LBL_FS = 13.0f;
#endif
    const float CX        = WX + 10.0f;
    const float CONT_Y    = WY + TITLEBAR_HEIGHT + 26.0f;
    const float CY        = CONT_Y + 10.0f;
    const float ROW       = 32.0f;

    constexpr float CONTROL_GAP = 18.0f;
    const float SLR_X = CX + LBL_W + 5.0f + SLR_VAL_W + 5.0f + CONTROL_GAP;
    // Reserve CFG_SCROLL_W + 4 px (2 px gap each side) for the tab scrollbar
    const float SLR_W = (WX + WW - 10.0f - CFG_SCROLL_W - 4.0f) - SLR_X;

    auto VAL_X = [&]{ return CX + LBL_W + 5.0f; };  // 240
    auto CONTROL_X = [&]{ return VAL_X() + CONTROL_GAP; };

    auto addLabel = [&](const std::string& id, float x, float y, float w, float h,
                        const std::wstring& text, float fs = 13.0f, bool vis = true) {
        GUIControl c;
        c.type = GUIControlType::TextArea; c.id = id;
        c.position = Vector2(x, y);  c.size = Vector2(w, h);
        c.bgColor = MyColor(0, 0, 0, 0);
        c.hoverColor = MyColor(0, 0, 0, 0);
        c.bgTextureId = c.bgTextureHoverId = int(BlitObj2DIndexType::NONE);
        c.txtColor = MyColor(210, 210, 210, 255);
        c.label = text;  c.lblFontSize = fs;  c.isVisible = vis;
        configWindow->AddControl(c);
    };

    auto addButton = [&](const std::string& id, float x, float y, float w, float h,
                         const std::wstring& lbl, float fs, bool vis,
                         std::function<void()> onClick,
                         uint8_t bgAlpha = 255) {
        GUIControl c;
        c.type = GUIControlType::Button; c.id = id;
        c.position = Vector2(x, y);  c.size = Vector2(w, h);
        c.bgColor    = MyColor(20, 20, 35, bgAlpha);   // bgAlpha controls default-state opacity
        c.hoverColor = MyColor(60, 60, 90, 255);        // always fully solid on hover
        c.bgTextureId = c.bgTextureHoverId = int(BlitObj2DIndexType::IMG_BUTTONUP1);
        c.txtColor = MyColor(210, 210, 210, 255);
        // Configuration actions use the retained GUI button hit-testing but a
        // vector-console gradient and bright hover state for clearer feedback.
        c.useGradient = true;
        c.gradientTopColor = MyColor(44, 92, 142, bgAlpha);
        c.gradientBottomColor = MyColor(10, 24, 52, bgAlpha);
        c.bold = true;
        c.label = lbl;  c.lblFontSize = fs;  c.isVisible = vis;
        c.onMouseBtnDown = onClick;
        configWindow->AddControl(c);
    };

    // label | [==O== ON/OFF toggle slider]
    auto addTogSlider = [&](const std::string& pfx, float y, const std::wstring& name,
                            bool initState, bool vis, int tabIdx,
                            std::function<void(bool)> onChange) {
        addLabel(pfx + "_lbl", CX, y, LBL_W, ROW_H, name, LBL_FS, vis);
        GUIControl tc;
        tc.type             = GUIControlType::ToggleSlider;
        tc.id               = pfx + "_tog";
        tc.position         = Vector2(CONTROL_X(), y);
        tc.size             = Vector2(52.0f, ROW_H);
        tc.isVisible        = vis;
        tc.bgColor          = MyColor(0, 0, 0, 0);
        tc.hoverColor       = MyColor(0, 0, 0, 0);
        tc.bgTextureId      = int(BlitObj2DIndexType::NONE);
        tc.bgTextureHoverId = int(BlitObj2DIndexType::NONE);
        tc.sliderMin        = 0.0f;
        tc.sliderMax        = 1.0f;
        tc.sliderValue      = initState ? 1.0f : 0.0f;
        tc.onSliderChanged  = [actTab, tabIdx, onChange](float v) {
            if (*actTab != tabIdx) return;
            onChange(v >= 0.5f);
        };
        configWindow->AddControl(tc);
    };

    // label | read-only value
    auto addInfoRow = [&](const std::string& pfx, float y, const std::wstring& name,
                          const std::wstring& val, bool vis) {
        addLabel(pfx + "_lbl", CX,      y, LBL_W,                                          ROW_H, name, LBL_FS, vis);
        addLabel(pfx + "_val", VAL_X(), y, (WX + WW - 10.0f - CFG_SCROLL_W - 4.0f) - VAL_X(), ROW_H, val,  LBL_FS, vis);
    };

    // GROUP SEPARATOR (Video tab).  A gold group title on its own row; the ANIMATED BAR under it is drawn by onCustomRender (it finds these "t2_sepN_lbl" controls, so the bar scrolls and is
    // clipped with the tab).  The first group has no gap above it, the others get kSepGap.  `y` is advanced past the title row.
    int sepCount = 0;
    auto addSep = [&](float& y, const std::wstring& title, bool first) {
        if (!first) y += kSepGap;
        GUIControl c;
        c.type = GUIControlType::TextArea; c.id = "t2_sep" + std::to_string(sepCount++) + "_lbl";
        c.position = Vector2(CX, y);  c.size = Vector2((WX + WW - 10.0f - CFG_SCROLL_W - 4.0f) - CX, ROW_H);
        c.bgColor = MyColor(0, 0, 0, 0);
        c.hoverColor = MyColor(0, 0, 0, 0);
        c.bgTextureId = c.bgTextureHoverId = int(BlitObj2DIndexType::NONE);
        c.txtColor = MyColor(255, 214, 96, 255);
        c.label = title;  c.lblFontSize = 13.0f;  c.isVisible = false;
        configWindow->AddControl(c);
        y += ROW;
    };

    // Helper to update a label control in the window
    auto updLabel = [weakWin](const std::string& id, const std::wstring& txt) {
        if (auto w = weakWin.lock())
            for (auto& c : w->controls)
                if (c.id == id) { c.label = txt; break; }
    };

    // Render Angle confirmation state (see CfgAnglePreview).  The confirmed angle starts as the one on screen when the window opens.
    auto anglePv = std::make_shared<CfgAnglePreview>();
    anglePv->confirmed = RenderAngle::Get();
    // Put the last confirmed angle back: applied live, and the slider + its readout follow.
    auto angleRevert = [weakWin, anglePv, updLabel]() {
        const int a = anglePv->confirmed.load();
        anglePv->phase = 0;
        config.myConfig.renderAngle = a;
        RenderAngle::Latch(a);
        updLabel("t2_rangle_val", RenderAngle::Name(a));
        if (auto w = weakWin.lock())
            for (auto& c : w->controls)
                if (c.id == "t2_rangle_sldr") { c.sliderValue = static_cast<float>(a); break; }
    };

    // label | readout | [==O==] horizontal slider
    // fmtFn formats the raw float value for display; onChange applies it to config.
    auto addSliderRow = [&](const std::string& pfx, float y, const std::wstring& name,
                            bool vis, int tabIdx,
                            float sMin, float sMax, float sVal,
                            std::function<std::wstring(float)> fmtFn,
                            std::function<void(float)> onChange) {
        addLabel(pfx + "_lbl", CX,        y, LBL_W,     ROW_H, name,        LBL_FS, vis);
        addLabel(pfx + "_val", VAL_X(),   y, SLR_VAL_W, ROW_H, fmtFn(sVal), LBL_FS, vis);
        GUIControl sc;
        sc.type             = GUIControlType::HSlider;
        sc.id               = pfx + "_sldr";
        sc.position         = Vector2(SLR_X, y + 2.0f);
        sc.size             = Vector2(SLR_W, ROW_H - 4.0f);
        sc.isVisible        = vis;
        sc.bgColor          = MyColor(0, 0, 0, 0);
        sc.hoverColor       = MyColor(0, 0, 0, 0);
        sc.bgTextureId      = int(BlitObj2DIndexType::NONE);
        sc.bgTextureHoverId = int(BlitObj2DIndexType::NONE);
        sc.sliderMin        = sMin;
        sc.sliderMax        = sMax;
        sc.sliderValue      = sVal;
        sc.onSliderChanged  = [actTab, tabIdx, pfx, updLabel, fmtFn, onChange](float v) {
            if (*actTab != tabIdx) return;
            updLabel(pfx + "_val", fmtFn(v));
            onChange(v);
        };
        configWindow->AddControl(sc);
    };

    // Greys out a row (label, readout, slider / toggle) and blocks all input on it while
    // the parent option that owns it is switched off. Works for rows built by addSliderRow
    // (_lbl/_val/_sldr) and addTogSlider (_lbl/_tog).
    auto setRowEnabled = [weakWin](const std::string& pfx, bool enabled) {
        auto w = weakWin.lock();
        if (!w) return;
        const MyColor txt = enabled ? MyColor(210, 210, 210, 255) : MyColor(100, 100, 108, 255);
        for (auto& c : w->controls) {
            if (c.id == pfx + "_lbl" || c.id == pfx + "_val") {
                c.txtColor = txt;
            } else if (c.id == pfx + "_sldr" || c.id == pfx + "_tog") {
                c.isDisabled = !enabled;
                if (!enabled) { c.isPressed = false; c.isActive = false; }
            }
        }
    };

    // Re-evaluates which child rows of the Video tab are available. Assigned after the
    // Video tab is built; every parent toggle calls it so the change is instant.
    auto videoLocks = std::make_shared<std::function<void()>>();
    auto refreshVideoLocks = [videoLocks]() { if (*videoLocks) (*videoLocks)(); };

    // -----------------------------------------------------------------------
    // TITLEBAR — drawn entirely by onCustomRender (3-D look + circular close button)
    // The GUIControl is kept for drag-zone registration only; its own rendering is suppressed
    // by setting bgTextureId = NONE and bgColor fully transparent.
    // -----------------------------------------------------------------------
    {
        GUIControl tb;
        tb.type = GUIControlType::TitleBar;  tb.id = "titlebar";
        tb.position = Vector2(WX, WY);
        tb.size     = Vector2(WW, TITLEBAR_HEIGHT);
        tb.bgColor  = MyColor(0, 0, 0, 0);   // transparent — drawn by onCustomRender
        tb.bgTextureId = tb.bgTextureHoverId = int(BlitObj2DIndexType::NONE);
        tb.label = L"";  tb.isVisible = true;
        tb.onMouseBtnDown = [weakWin]() { if (auto w = weakWin.lock()) w->isDragging = true; };
        tb.onMouseBtnUp   = [weakWin]() { if (auto w = weakWin.lock()) w->isDragging = false; };
        configWindow->AddControl(tb);
    }

    // -----------------------------------------------------------------------
    // CIRCULAR CLOSE BUTTON — transparent Button positioned over the drawn circle.
    // Saves config and closes (mirrors Save but without restart prompt).
    // A shared atomic flag guards against double-fire.
    // -----------------------------------------------------------------------
    const float CLOSE_BTN_W = 22.0f;             // close button width
    const float CLOSE_BTN_H = TITLEBAR_HEIGHT - 4.0f;   // close button height
    {
        auto closeGuard = std::make_shared<std::atomic<bool>>(false);

        GUIControl cbBtn;
        cbBtn.type = GUIControlType::Button;  cbBtn.id = "btn_circleclose";
        cbBtn.position = Vector2(WX + WW - CLOSE_BTN_W - 3.0f, WY + 2.0f);
        cbBtn.size     = Vector2(CLOSE_BTN_W, CLOSE_BTN_H);
        cbBtn.bgColor  = MyColor(0, 0, 0, 0);       // fully transparent — circle is drawn by onCustomRender
        cbBtn.bgTextureId = cbBtn.bgTextureHoverId = int(BlitObj2DIndexType::NONE);
        cbBtn.label = L"";  cbBtn.lblFontSize = 1.0f;  cbBtn.isVisible = true;

        cbBtn.onMouseBtnDown = [this, WIN_NAME, closeGuard]() {
            if (closeGuard->exchange(true)) return;   // prevent double-fire
            soundManager.PlayImmediateSFX(SFX_ID::SFX_BEEP);
            config.saveConfig();
            auto* self = this;
            const auto win = WIN_NAME;
            self->ApplyWindowFadeCallback(GUIWindowFadeType::FadeOut, 0.35f, win,
                [self, win]() { self->RemoveWindow(win); });
        };
        configWindow->AddControl(cbBtn);
    }

    // -----------------------------------------------------------------------
    // TAB NAV BUTTONS
    // -----------------------------------------------------------------------
    const float TAB_Y = WY + TITLEBAR_HEIGHT;
    const float TAB_H = 26.0f;
    const float TAB_W = WW / static_cast<float>(kCfgTabCount);

    struct TabDef { const char* id; const wchar_t* lbl; int idx; };
    const TabDef TABS[kCfgTabCount] = {
        { "tbn0", L"Game Play",   0 },
        { "tbn1", L"Audio",       1 },
        { "tbn2", L"Video",       2 },
        { "tbn3", L"Controls",    3 },
    };
    for (const auto& t : TABS) {
        GUIControl btn;
        btn.type = GUIControlType::Button;  btn.id = t.id;
        btn.position = Vector2(WX + t.idx * TAB_W, TAB_Y);
        btn.size     = Vector2(TAB_W, TAB_H);
        btn.bgColor  = MyColor(30, 30, 50, 255);
        btn.hoverColor = MyColor(60, 60, 90, 255);
        btn.bgTextureId      = int(BlitObj2DIndexType::IMG_TAB_GUNMETALGRAY);
        btn.bgTextureHoverId = int(BlitObj2DIndexType::IMG_TAB_RED);
        btn.txtColor  = (t.idx == 0) ? MyColor(255, 220, 0, 255) : MyColor(150, 150, 150, 255);
        btn.label = t.lbl;  btn.lblFontSize = 13.0f;  btn.isVisible = true;
#if defined(__USE_OPENGL__)
        btn.bold = true;
#endif
        int idx = t.idx;
        btn.onMouseBtnDown = [doSwitchTab, idx]() {
            soundManager.PlayImmediateSFX(SFX_ID::SFX_BEEP);
            doSwitchTab(idx);
        };
        configWindow->AddControl(btn);
    }

    // -----------------------------------------------------------------------
    // CONTENT BEVEL
    // -----------------------------------------------------------------------
    const float CONT_H = 370.0f;
    {
        GUIControl bevel;
        bevel.type = GUIControlType::TextArea;  bevel.id = "container";
        bevel.position = Vector2(WX, CONT_Y);
        bevel.size     = Vector2(WW, CONT_H);
        bevel.bgColor  = MyColor(15, 15, 25, 220);   // raised from 128 to match window background
        bevel.bgTextureId = bevel.bgTextureHoverId = int(BlitObj2DIndexType::IMG_BEVEL1);
        bevel.label = L"";  bevel.isVisible = true;
        configWindow->AddControl(bevel);
    }

    // ===================================================================
    // TAB 0: GAME PLAY
    // Changes go directly into config.myConfig; camera reads fov/pitch live.
    // ===================================================================
    {
        float y = CY;

        addTogSlider("t0_dbg", y, L"Show Debug Info:", config.myConfig.showDebugInfo, true, 0,
            [](bool on) { config.myConfig.showDebugInfo = on; });
        y += ROW;
        config.myConfig.aiRecordSessions = true;
        addLabel("t0_airec_lbl", CX, y, LBL_W + SLR_VAL_W, ROW_H,
            L"AI Session History: REQUIRED (human + demo)", LBL_FS, false);
        y += ROW;
        addTogSlider("t0_airecall", y, L"Recall Last 3 Days at Startup:", config.myConfig.aiRecallRecent, false, 0,
            [](bool on) { config.myConfig.aiRecallRecent = on; });
        y += ROW;
        addTogSlider("t0_aiadapt", y, L"Learn and Adapt Strategies:", config.myConfig.aiAdaptiveStrategies, false, 0,
            [](bool on) { config.myConfig.aiAdaptiveStrategies = on; });
        y += ROW;
        addTogSlider("t0_airun", y, L"15 Second Restart Countdown:", config.myConfig.aiRestartCountdown, false, 0,
            [](bool on) { config.myConfig.aiRestartCountdown = on; });
        y += ROW;
        // Recording master enable, ALL platforms: OFF records no runs and the high-score tables offer no play-back.  On mobile / Apple
        // (RecordingGate::kMobileRecordingLimits) it also hides the Game Menu recording entry and makes HOME a no-op; on Windows / Linux the manual
        // HOME recording stays available.  Writes config.myConfig live, persisted by the existing Save path.
        addTogSlider("t0_rec", y, L"Enable Recording:", config.myConfig.enableRecording, true, 0,
            [](bool on) { config.myConfig.enableRecording = on; });
        y += ROW;
        // Auto Fire: ON = holding the fire key / pad button keeps firing; OFF = one shot per press (read live by PollGameInput and the games that read their own fire keys)
        addTogSlider("t0_autofire", y, L"Auto Fire:", config.myConfig.autoFire, false, 0,
            [](bool on) { config.myConfig.autoFire = on; });
        y += ROW;

        {   // LANGUAGE: English plus every language that has its Assets/Lang file
            const std::vector<Translator::Language> langs = Translator::Get().Available();
            addLabel("t0_lang_lbl", CX, y, LBL_W, ROW_H, L"Language:", LBL_FS, true);
            GUIControl cb;
            cb.type = GUIControlType::ComboBox; cb.id = "t0_lang_cmb";
            cb.position = Vector2(CONTROL_X(), y); cb.size = Vector2(220.0f, ROW_H);
            cb.isVisible = true;
            cb.bgColor = MyColor(30, 30, 50, 255); cb.hoverColor = MyColor(60, 60, 90, 255); cb.txtColor = MyColor(230, 235, 255, 255);
            cb.lblFontSize = LBL_FS; cb.listItemHeight = 22; cb.dropdownMaxRows = 10;
            cb.selectedIndex = 0;
            std::vector<std::string> codes;
            for (const Translator::Language& l : langs)
            {
                if (config.myConfig.language == l.code) cb.selectedIndex = static_cast<int>(codes.size());
                cb.items.push_back(Translator::Get().IsInstalled(l.code) ? std::wstring(l.name) : std::wstring(l.name) + L"  (download)"); codes.push_back(l.code);
            }
            cb.onSelectionChanged = [codes](int i) { if (i >= 0 && i < static_cast<int>(codes.size())) config.myConfig.language = codes[static_cast<size_t>(i)]; };
            configWindow->AddControl(cb);
        }
        y += ROW;
        // Demo Play Length: the slider steps through the offered lengths only; read live by the demo loop (see GamingAI::DemoTimeLimit)
        addSliderRow("t0_demolen", y, L"Demo Play Length:", false, 0,
            0.0f, static_cast<float>(kDemoLengthCount - 1), static_cast<float>(DemoLengthIndex(config.myConfig.demoLengthMinutes)),
            [](float v) {
                const int minutes = kDemoLengthMinutes[std::clamp(static_cast<int>(std::round(v)), 0, kDemoLengthCount - 1)];
                return CfgFmtInt(minutes) + (minutes == kDemoLengthMinutes[kDemoLengthCount - 1] ? L" Max" : L" Min");
            },
            [](float v) { config.myConfig.demoLengthMinutes = kDemoLengthMinutes[std::clamp(static_cast<int>(std::round(v)), 0, kDemoLengthCount - 1)]; });

    }

    // ===================================================================
    // TAB 1: AUDIO
    // Sliders modify config.myConfig and call config.applyLive() immediately.
    // Volumes 0-64 match the OSD / SoundManager / XMPlayer APIs.
    // ===================================================================
    {
        float y = CY;

        addSliderRow("t1_mvol", y, L"Master Volume:", false, 1,
            0.0f, 64.0f, (float)config.myConfig.masterVolume,
            [](float v) { return CfgFmtInt(std::clamp((int)std::round(v), 0, 64)); },
            [](float v) {
                config.myConfig.masterVolume = std::clamp((int)std::round(v), 0, 64);
                config.applyLive();
            });
        y += ROW;

        addSliderRow("t1_muvol", y, L"Music Volume:", false, 1,
            0.0f, 64.0f, (float)config.myConfig.musicVolume,
            [](float v) { return CfgFmtInt(std::clamp((int)std::round(v), 0, 64)); },
            [](float v) {
                config.myConfig.musicVolume = std::clamp((int)std::round(v), 0, 64);
                config.applyLive();
            });
        y += ROW;

        addSliderRow("t1_avol", y, L"Ambient Volume:", false, 1,
            0.0f, 64.0f, (float)config.myConfig.ambientVolume,
            [](float v) { return CfgFmtInt(std::clamp((int)std::round(v), 0, 64)); },
            [](float v) {
                config.myConfig.ambientVolume = std::clamp((int)std::round(v), 0, 64);
                config.applyLive();
            });
        y += ROW;

        addSliderRow("t1_dvol", y, L"Dialog Volume:", false, 1,
            0.0f, 64.0f, (float)config.myConfig.dialogVolume,
            [](float v) { return CfgFmtInt(std::clamp((int)std::round(v), 0, 64)); },
            [](float v) {
                config.myConfig.dialogVolume = std::clamp((int)std::round(v), 0, 64);
                config.applyLive();
            });
        y += ROW;

        addTogSlider("t1_pmus", y, L"Play Music:", config.myConfig.playMusic, false, 1,
            [](bool on) {
                config.myConfig.playMusic = on;
                config.applyLive();
            });
        y += ROW;

        addTogSlider("t1_tts", y, L"Text-to-Speech:", config.myConfig.UseTTS, false, 1,
            [](bool on) {
                config.myConfig.UseTTS = on;
                config.applyLive();
            });
        y += ROW;

        // 0.0 - 1.0, the range the speech engine actually has (SAPI volume is 0 - 100 % and cannot amplify).  The slider used to run 0 - 5, so everything above 1.0 - four fifths of
        // its travel - was the same maximum volume and the setting looked as if it was not being applied.
        addSliderRow("t1_ttsvol", y, L"TTS Volume:", false, 1,
            0.0f, 1.0f, std::clamp((float)config.myConfig.TTSVolume, 0.0f, 1.0f),
            [](float v) { return CfgFmtFloat((long double)v, 2); },
            [](float v) {
                config.myConfig.TTSVolume = (long double)std::clamp(v, 0.0f, 1.0f);
                config.applyLive();
            });
        y += ROW;

        addSliderRow("t1_micvol", y, L"Microphone Volume:", false, 1,
            0.0f, 1.0f, (float)config.myConfig.microphoneVolume,
            [](float v) { return CfgFmtFloat((long double)v, 2); },
            [](float v) {
                config.myConfig.microphoneVolume = (long double)std::clamp(v, 0.0f, 1.0f);
                config.applyLive();
            });
    }

    // ===================================================================
    // TAB 2: VIDEO
    // All settings flag needsVideoRestart; renderer/OS changes take effect
    // only after a game restart. The config is saved immediately on Save.
    // Row order: FOV, Renderer, Display Mode, Resolution, Refresh Rate,
    //            Aspect Ratio, toggles, Near Plane, Far Plane.
    // ===================================================================
    {
        float y = CY;

        addSep(y, L"DISPLAY AND RENDERER", true);

        // --- Render Angle (desktop only; see RenderAngle.h) - FIRST row of the Video tab (user request) ---
        // Turns the whole picture 0 / 90 / 180 / 270 degrees for arcade (vertical monitor) and table cabinets.
        // At 90 / 270 the games get a portrait screen.  LIVE PREVIEW: every step of the slider is applied at once (each renderer
        // rebuilds its frame targets at the top of its next frame), so the user sees how the angle fits before keeping it.
        // Save keeps it (no restart needed); Close puts back the angle that was in use when the window opened.
        #if CPGE_RENDER_ANGLE_SUPPORTED
            addSliderRow("t2_rangle", y, L"Render Angle:",
                false, 2,
                0.0f, 3.0f, (float)std::clamp(config.myConfig.renderAngle, 0, 3),
                [](float v) -> std::wstring {
                    return RenderAngle::Name(std::clamp((int)std::round(v), 0, 3));
                },
                [anglePv](float v) {
                    const int a = std::clamp((int)std::round(v), 0, 3);
                    if (a == RenderAngle::Get()) return;                    // no change
                    config.myConfig.renderAngle = a;
                    RenderAngle::Latch(a);                                  // the renderers pick it up on their next frame
                    if (a == anglePv->confirmed.load()) { anglePv->phase = 0; return; }     // back on the confirmed angle: nothing to confirm
                    anglePv->t0Ms  = CfgNowMs();                            // a new angle: 5 s to look, then the 30 s confirm countdown
                    anglePv->phase = 1;
                });
            y += ROW;

            // The confirmation row (hidden while nothing is pending - onCustomRender shows it and runs the countdown).
            addLabel("t2_rang_cd", CX, y, 330.0f, ROW_H, L"", LBL_FS, false);
            addButton("t2_rang_keep", CX + 340.0f, y + 2.0f, 100.0f, ROW_H - 4.0f, L"Keep", 13.0f, false,
                [anglePv]() {
                    soundManager.PlayImmediateSFX(SFX_ID::SFX_BEEP);
                    anglePv->confirmed = RenderAngle::Get();                // this angle is now the one to keep
                    anglePv->phase = 0;
                });
            addButton("t2_rang_back", CX + 450.0f, y + 2.0f, 100.0f, ROW_H - 4.0f, L"Revert", 13.0f, false,
                [angleRevert]() {
                    soundManager.PlayImmediateSFX(SFX_ID::SFX_BEEP);
                    angleRevert();
                });
            y += ROW;
        #endif

        // --- Renderer (always 4 entries on Windows; hidden on platforms with only 1) ---
        #if defined(PLATFORM_ANDROID)
            constexpr bool kChooseRenderer = false, kChooseDisplayMode = false;   // one renderer per APK; always full screen
        #else
            constexpr bool kChooseRenderer = true, kChooseDisplayMode = true;
        #endif
        if (kChooseRenderer && RENDERER_COUNT > 1) {
            int rendSliderStart = std::clamp(config.myConfig.rendererType, 0, RENDERER_COUNT - 1);
            addSliderRow("t2_renderer", y, L"Renderer:",
                false, 2,
                0.0f, (float)(RENDERER_COUNT - 1),
                (float)rendSliderStart,
                [](float v) -> std::wstring {
                    int i = std::clamp((int)std::round(v), 0, RENDERER_COUNT - 1);
                    return AVAILABLE_RENDERERS[i].name;
                },
                [needsVideoRestart](float v) {
                    int i = std::clamp((int)std::round(v), 0, RENDERER_COUNT - 1);
                    config.myConfig.rendererType = AVAILABLE_RENDERERS[i].type;
                    *needsVideoRestart = true;
                });
            y += ROW;
        }

        // --- Display Mode (0=Windowed / 1=Borderless / 2=Full Screen) ---
        if (kChooseDisplayMode) {
        addSliderRow("t2_disp", y, L"Screen Display:",
            false, 2,
            0.0f, 2.0f, (float)std::clamp(config.myConfig.displayMode, 0, 2),
            [](float v) -> std::wstring {
                return DISP_MODE_NAMES[std::clamp((int)std::round(v), 0, 2)];
            },
            [needsVideoRestart](float v) {
                config.myConfig.displayMode = std::clamp((int)std::round(v), 0, 2);
                *needsVideoRestart = true;
            });
        y += ROW;
        }

        // --- Resolution (slider left = lowest res, right = highest res) ---
        // uniqueRes is sorted largest-first, so invert: realIdx = (size-1) - sliderPos
        {
            int  resCount  = (int)uniqueRes->size();
            float resMax   = resCount > 0 ? (float)(resCount - 1) : 0.0f;
            float resStart = resCount > 0 ? (float)(resCount - 1 - startResIdx) : 0.0f;

            addSliderRow("t2_res", y, L"Resolution:",
                false, 2,
                0.0f, resMax, resStart,
                [uniqueRes](float v) -> std::wstring {
                    if (uniqueRes->empty()) return L"N/A";
                    int sz = (int)uniqueRes->size();
                    int i  = sz - 1 - std::clamp((int)std::round(v), 0, sz - 1);
                    auto& r = (*uniqueRes)[i];
                    return std::to_wstring(r.first) + L"x" + std::to_wstring(r.second);
                },
                [allModes, uniqueRes, resIdx, rateVec, rateIdx, needsVideoRestart,
                 weakWin, updLabel, aspRatios, aspIdx](float v) {
                    if (uniqueRes->empty()) return;
                    int sz = (int)uniqueRes->size();
                    int i  = sz - 1 - std::clamp((int)std::round(v), 0, sz - 1);
                    *resIdx = i;
                    auto& r = (*uniqueRes)[i];
                    config.myConfig.resolutionWidth  = r.first;
                    config.myConfig.resolutionHeight = r.second;
                    *rateVec = RatesFor(*allModes, r.first, r.second);
                    *rateIdx = 0;
                    if (!rateVec->empty()) config.myConfig.refreshRate = (*rateVec)[0];
                    config.myConfig.aspectRatio = LookupAspectRatio(r.first, r.second);
                    {
                        float newAsp = (float)config.myConfig.aspectRatio;
                        int newAspIdx = 0;
                        for (int j = 0; j < (int)aspRatios->size(); ++j)
                            if (std::abs((*aspRatios)[j].value - newAsp) < 0.005f) { newAspIdx = j; break; }
                        *aspIdx = newAspIdx;
                        updLabel("t2_asp_val", aspRatios->empty() ? L"N/A" : (*aspRatios)[newAspIdx].name);
                        if (auto w2 = weakWin.lock())
                            for (auto& c2 : w2->controls)
                                if (c2.id == "t2_asp_sldr") { c2.sliderValue = (float)newAspIdx; break; }
                    }
                    *needsVideoRestart = true;
                    // Rebuild rate slider; default to highest rate = rightmost position
                    float newMax = rateVec->empty() ? 0.0f : (float)((int)rateVec->size() - 1);
                    if (auto w = weakWin.lock())
                        for (auto& c : w->controls)
                            if (c.id == "t2_hz_sldr") {
                                c.sliderMin = 0.0f; c.sliderMax = newMax; c.sliderValue = newMax;
                                break;
                            }
                    updLabel("t2_hz_val",
                        rateVec->empty() ? L"N/A"
                        : std::to_wstring((*rateVec)[0]) + L" Hz");
                });
            y += ROW;
        }

        // --- Refresh Rate (slider left = lowest Hz, right = highest Hz) ---
        // rateVec is sorted highest-first, so invert: realIdx = (size-1) - sliderPos
        {
            int   rateCount = (int)startRates.size();
            float rateMax   = rateCount > 0 ? (float)(rateCount - 1) : 0.0f;
            float rateStart = rateCount > 0 ? (float)(rateCount - 1 - startRateIdx) : 0.0f;

            addSliderRow("t2_hz", y, L"Refresh Rate:",
                false, 2,
                0.0f, rateMax, rateStart,
                [rateVec](float v) -> std::wstring {
                    if (rateVec->empty()) return L"N/A";
                    int sz = (int)rateVec->size();
                    int i  = sz - 1 - std::clamp((int)std::round(v), 0, sz - 1);
                    return std::to_wstring((*rateVec)[i]) + L" Hz";
                },
                [rateVec, rateIdx, needsVideoRestart](float v) {
                    if (rateVec->empty()) return;
                    int sz = (int)rateVec->size();
                    int i  = sz - 1 - std::clamp((int)std::round(v), 0, sz - 1);
                    *rateIdx = i;
                    config.myConfig.refreshRate = (*rateVec)[i];
                    #if !defined(PLATFORM_ANDROID)
                    *needsVideoRestart = true;              // Android applies the rate at once
                    #endif
                });
            y += ROW;
        }

        // --- Aspect Ratio (auto-updated when Resolution changes) ---
        {
            float aspMax = aspRatios->empty() ? 0.0f : (float)((int)aspRatios->size() - 1);
            addSliderRow("t2_asp", y, L"Aspect Ratio:",
                false, 2,
                0.0f, aspMax, (float)startAspIdx,
                [aspRatios](float v) -> std::wstring {
                    if (aspRatios->empty()) return L"N/A";
                    int i = std::clamp((int)std::round(v), 0, (int)aspRatios->size() - 1);
                    return (*aspRatios)[i].name;
                },
                [aspRatios, aspIdx, needsVideoRestart](float v) {
                    if (aspRatios->empty()) return;
                    int i = std::clamp((int)std::round(v), 0, (int)aspRatios->size() - 1);
                    *aspIdx = i;
                    config.myConfig.aspectRatio = (long double)(*aspRatios)[i].value;
                    *needsVideoRestart = true;
                });
        }
        y += ROW;

        // --- Toggles (all require restart) ---
        addTogSlider("t2_vsync", y, L"Vertical Sync:", config.myConfig.enableVSync, false, 2,
            [needsVideoRestart](bool on) {
                config.myConfig.enableVSync = on;
                *needsVideoRestart = true;
            });
        y += ROW;

        addTogSlider("t2_tripbuf", y, L"Triple Buffering:", config.myConfig.buffering != 0, false, 2,
            [needsVideoRestart](bool on) {
                config.myConfig.buffering = on ? 1 : 0;
                *needsVideoRestart = true;
            });
        y += ROW;

        addSep(y, L"CAMERA AND FIELD OF VIEW", false);

        // --- Field of View (applies live; no restart needed) ---
        addSliderRow("t2_fov", y, L"Field of View:", false, 2,
            20.0f, 120.0f, (float)config.myConfig.fov,
            [](float v) { return CfgFmtFloat((long double)std::round(v), 1); },
            [](float v) {
                config.myConfig.fov = (long double)std::clamp(std::round(v), 20.0f, 120.0f);
                config.applyLive();
            });
        y += ROW;

        addTogSlider("t2_autofov", y, L"Auto FOV (Performance):", config.myConfig.autoFov, false, 2,
            [refreshVideoLocks](bool on) {
                config.myConfig.autoFov = on;
                config.applyLive();
                refreshVideoLocks();
            });
        y += ROW;

        // --- Near / Far Plane (apply live; moved from Game Play tab) ---
        addSliderRow("t2_near", y, L"Near Plane:", false, 2,
            0.1f, 2.0f, (float)config.myConfig.nearPlane,
            [](float v) { return CfgFmtFloat((long double)v, 2); },
            [](float v) { config.myConfig.nearPlane = (long double)std::clamp(v, 0.1f, 2.0f); });
        y += ROW;

        addSliderRow("t2_far", y, L"Far Plane:", false, 2,
            500.0f, 2000.0f, (float)config.myConfig.farPlane,
            [](float v) { return CfgFmtInt((int)std::round(v)); },
            [](float v) { config.myConfig.farPlane = (long double)std::clamp(std::round(v), 500.0f, 2000.0f); });
        y += ROW;

        addSep(y, L"ANTI-ALIASING", false);

        // --- Anti-Aliasing group: master switch -> MSAA -> MSAA sample count ---
        // MSAA is only available while Anti-Aliasing is on, and the sample count only while MSAA is on.
        addTogSlider("t2_aa", y, L"Anti-Aliasing:", config.myConfig.antiAliasingEnabled, false, 2,
            [needsVideoRestart, refreshVideoLocks](bool on) {
                config.myConfig.antiAliasingEnabled = on;
                *needsVideoRestart = true;
                refreshVideoLocks();
            });
        y += ROW;

        addTogSlider("t2_msaa", y, L"MSAA:", config.myConfig.msaaEnabled, false, 2,
            [needsVideoRestart, refreshVideoLocks](bool on) {
                config.myConfig.msaaEnabled = on;
                *needsVideoRestart = true;
                refreshVideoLocks();
            });
        y += ROW;

        addSliderRow("t2_msaasmp", y, L"MSAA Samples:", false, 2,
            0.0f, 2.0f, (float)(config.myConfig.msaaSamples >= 8 ? 2 : (config.myConfig.msaaSamples >= 4 ? 1 : 0)),
            [](float v) -> std::wstring {
                static const wchar_t* kMsaaNames[3] = { L"2x", L"4x", L"8x" };
                return kMsaaNames[std::clamp((int)std::round(v), 0, 2)];
            },
            [needsVideoRestart](float v) {
                static const int kMsaaCounts[3] = { 2, 4, 8 };
                const int s = kMsaaCounts[std::clamp((int)std::round(v), 0, 2)];
                if (s != config.myConfig.msaaSamples)
                    *needsVideoRestart = true;
                config.myConfig.msaaSamples = s;
            });
        y += ROW;

        addSep(y, L"3D MODEL MANAGEMENT", false);

        addTogSlider("t2_mip", y, L"Mip Mapping:", config.myConfig.MipMapping, false, 2,
            [needsVideoRestart](bool on) {
                config.myConfig.MipMapping = on;
                *needsVideoRestart = true;
            });
        y += ROW;

        addTogSlider("t2_cull", y, L"Back Face Culling:", config.myConfig.BackCulling, false, 2,
            [needsVideoRestart](bool on) {
                config.myConfig.BackCulling = on;
                *needsVideoRestart = true;
            });
        y += ROW;

        addSep(y, L"SHADOWING", false);

        // --- Shadow options (see Lights.h BuildShadowFrame) ---
        // Shadows / Spot / Point / Distance are read every frame and apply live;
        // Quality changes the shadow map resolution and needs a video restart.
        addTogSlider("t2_shadows", y, L"Shadows:", config.myConfig.shadowsEnabled, false, 2,
            [refreshVideoLocks](bool on) {
                config.myConfig.shadowsEnabled = on;
                refreshVideoLocks();
            });
        y += ROW;

        addSliderRow("t2_shq", y, L"Shadow Quality:", false, 2,
            0.0f, 2.0f, (float)std::clamp(config.myConfig.shadowQuality, 0, 2),
            [](float v) -> std::wstring {
                static const wchar_t* kShadowQualityNames[3] = { L"Low", L"Medium", L"High" };
                return kShadowQualityNames[std::clamp((int)std::round(v), 0, 2)];
            },
            [needsVideoRestart](float v) {
                const int q = std::clamp((int)std::round(v), 0, 2);
                if (q != config.myConfig.shadowQuality)
                    *needsVideoRestart = true;
                config.myConfig.shadowQuality = q;
            });
        y += ROW;

        addSliderRow("t2_shspot", y, L"Spot Shadows:", false, 2,
            0.0f, 8.0f, (float)std::clamp(config.myConfig.maxSpotShadows, 0, 8),
            [](float v) { return CfgFmtInt(std::clamp((int)std::round(v), 0, 8)); },
            [](float v) { config.myConfig.maxSpotShadows = std::clamp((int)std::round(v), 0, 8); });
        y += ROW;

        addSliderRow("t2_shpoint", y, L"Point Shadows:", false, 2,
            0.0f, 4.0f, (float)std::clamp(config.myConfig.maxPointShadows, 0, 4),
            [](float v) { return CfgFmtInt(std::clamp((int)std::round(v), 0, 4)); },
            [](float v) { config.myConfig.maxPointShadows = std::clamp((int)std::round(v), 0, 4); });
        y += ROW;

        addSliderRow("t2_shdist", y, L"Shadow Distance:", false, 2,
            50.0f, 1000.0f, (float)std::clamp(config.myConfig.shadowDistance, 50.0L, 1000.0L),
            [](float v) { return CfgFmtInt((int)std::round(v)); },
            [](float v) { config.myConfig.shadowDistance = (long double)std::clamp(std::round(v), 50.0f, 1000.0f); });
        y += ROW;

        addTogSlider("t2_vqshadow", y, L"Vector Shadows:", config.myConfig.vectorShadows, false, 2,
            [](bool on) { config.myConfig.vectorShadows = on; });
        y += ROW;

        addSep(y, L"LIGHTING AND EMISSION", false);

        // --- Emission (applies live in every renderer; 1.00 = the model's authored emissive strength) ---
        addTogSlider("t2_emis", y, L"Emission:", config.myConfig.emissionEnabled, false, 2,
            [refreshVideoLocks](bool on) {
                config.myConfig.emissionEnabled = on;
                refreshVideoLocks();
            });
        y += ROW;

        addSliderRow("t2_emisint", y, L"Emission Intensity:", false, 2,
            0.0f, 3.0f, (float)std::clamp(config.myConfig.emissionIntensity, 0.0L, 3.0L),
            [](float v) { return CfgFmtFloat((long double)v, 2); },
            [](float v) { config.myConfig.emissionIntensity = (long double)std::clamp(v, 0.0f, 3.0f); });
        y += ROW;

        // Vector Lighting: how finely the vector shading is stepped and how much tone it carries (a sky / ground gradient on every face, cool shadows, warm highlights, edge depth), and how many
        // gradient steps the games' own lit floors, walls and light pools use.  Applies live; see g_vlq in main.cpp.
        addSliderRow("t2_vlight", y, L"Vector Lighting:", false, 2,
            0.0f, 3.0f, (float)std::clamp(config.myConfig.vectorLighting, 0, 3),
            [](float v) -> std::wstring {
                static const wchar_t* kVectorLightNames[4] = { L"Low", L"Medium", L"High", L"Ultra" };
                return kVectorLightNames[std::clamp((int)std::round(v), 0, 3)];
            },
            [](float v) { config.myConfig.vectorLighting = std::clamp((int)std::round(v), 0, 3); });
        y += ROW;

        addSep(y, L"SCENE REFLECTIONS", false);

        // --- Scene reflection options (see "Scene Reflections" in Lights.h) ---
        // Everything applies live except Quality (cube map size), which needs a video restart.
        addTogSlider("t2_refl", y, L"Reflections:", config.myConfig.reflectionsEnabled, false, 2,
            [refreshVideoLocks](bool on) {
                config.myConfig.reflectionsEnabled = on;
                refreshVideoLocks();
            });
        y += ROW;

        addSliderRow("t2_reflq", y, L"Reflection Quality:", false, 2,
            0.0f, 2.0f, (float)std::clamp(config.myConfig.reflectionQuality, 0, 2),
            [](float v) -> std::wstring {
                static const wchar_t* kReflQualityNames[3] = { L"Low", L"Medium", L"High" };
                return kReflQualityNames[std::clamp((int)std::round(v), 0, 2)];
            },
            [needsVideoRestart](float v) {
                const int q = std::clamp((int)std::round(v), 0, 2);
                if (q != config.myConfig.reflectionQuality)
                    *needsVideoRestart = true;
                config.myConfig.reflectionQuality = q;
            });
        y += ROW;

        addSliderRow("t2_reflstr", y, L"Reflection Strength:", false, 2,
            0.0f, 2.0f, (float)std::clamp(config.myConfig.reflectionStrength, 0.0L, 2.0L),
            [](float v) { return CfgFmtFloat((long double)v, 2); },
            [](float v) { config.myConfig.reflectionStrength = (long double)std::clamp(v, 0.0f, 2.0f); });
        y += ROW;

        addSliderRow("t2_reflblur", y, L"Reflection Blur:", false, 2,
            0.0f, 3.0f, (float)std::clamp(config.myConfig.reflectionBlur, 0.0L, 3.0L),
            [](float v) { return CfgFmtFloat((long double)v, 1); },
            [](float v) { config.myConfig.reflectionBlur = (long double)std::clamp(v, 0.0f, 3.0f); });
        y += ROW;

        addTogSlider("t2_refllive", y, L"Live Scene Reflections:", config.myConfig.reflectionLive, false, 2,
            [refreshVideoLocks](bool on) {
                config.myConfig.reflectionLive = on;
                refreshVideoLocks();
            });
        y += ROW;

        addSliderRow("t2_reflupd", y, L"Reflection Update:", false, 2,
            0.0f, 2.0f, (float)std::clamp(config.myConfig.reflectionUpdate, 0, 2),
            [](float v) -> std::wstring {
                static const wchar_t* kReflUpdateNames[3] = { L"Slow", L"Normal", L"Every Frame" };
                return kReflUpdateNames[std::clamp((int)std::round(v), 0, 2)];
            },
            [](float v) { config.myConfig.reflectionUpdate = std::clamp((int)std::round(v), 0, 2); });
        y += ROW;

        addSep(y, L"PLANAR REFLECTIONS", false);

        // --- Planar reflection options (see "Planar Reflections" in Lights.h) ---
        // Everything applies live except Quality (mirror render target size), which needs a video restart.
        addTogSlider("t2_planar", y, L"Planar Reflections:", config.myConfig.planarEnabled, false, 2,
            [refreshVideoLocks](bool on) {
                config.myConfig.planarEnabled = on;
                refreshVideoLocks();
            });
        y += ROW;

        addSliderRow("t2_planarq", y, L"Planar Quality:", false, 2,
            0.0f, 2.0f, (float)std::clamp(config.myConfig.planarQuality, 0, 2),
            [](float v) -> std::wstring {
                static const wchar_t* kPlanarQualityNames[3] = { L"Low", L"Medium", L"High" };
                return kPlanarQualityNames[std::clamp((int)std::round(v), 0, 2)];
            },
            [needsVideoRestart](float v) {
                const int q = std::clamp((int)std::round(v), 0, 2);
                if (q != config.myConfig.planarQuality)
                    *needsVideoRestart = true;
                config.myConfig.planarQuality = q;
            });
        y += ROW;

        addSliderRow("t2_planarstr", y, L"Planar Strength:", false, 2,
            0.0f, 1.0f, (float)std::clamp(config.myConfig.planarStrength, 0.0L, 1.0L),
            [](float v) { return CfgFmtFloat((long double)v, 2); },
            [](float v) { config.myConfig.planarStrength = (long double)std::clamp(v, 0.0f, 1.0f); });
        y += ROW;

        addSliderRow("t2_planardist", y, L"Planar Distortion:", false, 2,
            0.0f, 1.0f, (float)std::clamp(config.myConfig.planarDistortion, 0.0L, 1.0L),
            [](float v) { return CfgFmtFloat((long double)v, 2); },
            [](float v) { config.myConfig.planarDistortion = (long double)std::clamp(v, 0.0f, 1.0f); });
        y += ROW;

        addSliderRow("t2_planarmax", y, L"Planar Surfaces:", false, 2,
            1.0f, 4.0f, (float)std::clamp(config.myConfig.planarMaxPlanes, 1, 4),
            [](float v) { return CfgFmtInt(std::clamp((int)std::round(v), 1, 4)); },
            [](float v) { config.myConfig.planarMaxPlanes = std::clamp((int)std::round(v), 1, 4); });
        y += ROW;

        addSliderRow("t2_planarupd", y, L"Planar Update:", false, 2,
            0.0f, 2.0f, (float)std::clamp(config.myConfig.planarUpdate, 0, 2),
            [](float v) -> std::wstring {
                static const wchar_t* kPlanarUpdateNames[3] = { L"Every Frame", L"Every 2nd Frame", L"Every 3rd Frame" };
                return kPlanarUpdateNames[std::clamp((int)std::round(v), 0, 2)];
            },
            [](float v) { config.myConfig.planarUpdate = std::clamp((int)std::round(v), 0, 2); });
        y += ROW;

        addSep(y, L"IMAGE ADJUSTMENT", false);

        // --- Display image adjustment (persisted in GameConfig.cfg; 1.00 = neutral) ---
        addSliderRow("t2_bright", y, L"Brightness:", false, 2,
            0.5f, 1.5f, (float)std::clamp(config.myConfig.brightness, 0.5L, 1.5L),
            [](float v) { return CfgFmtFloat((long double)v, 2); },
            [](float v) { config.myConfig.brightness = (long double)std::clamp(v, 0.5f, 1.5f); });
        y += ROW;

        addSliderRow("t2_contrast", y, L"Contrast:", false, 2,
            0.5f, 1.5f, (float)std::clamp(config.myConfig.contrast, 0.5L, 1.5L),
            [](float v) { return CfgFmtFloat((long double)v, 2); },
            [](float v) { config.myConfig.contrast = (long double)std::clamp(v, 0.5f, 1.5f); });
        y += ROW;

        addSep(y, L"VECTOR SYSTEM", false);

        // --- Vector system quality (ALL of these apply live - the vector demo reads them every frame - and persist in GameConfig.cfg) ---
        // Auto adapts the detail to hold the target frame rate; Low / Medium / High are fixed levels.  See VecQualityUpdate in main.cpp.
        addSliderRow("t2_vq", y, L"Vector Quality:", false, 2,
            0.0f, 3.0f, (float)std::clamp(config.myConfig.vectorQuality, 0, 3),
            [](float v) -> std::wstring {
                static const wchar_t* kVectorQualityNames[4] = { L"Auto", L"Low", L"Medium", L"High" };
                return kVectorQualityNames[std::clamp((int)std::round(v), 0, 3)];
            },
            [refreshVideoLocks](float v) {
                config.myConfig.vectorQuality = std::clamp((int)std::round(v), 0, 3);
                refreshVideoLocks();                                   // refresh the live Video dependencies
            });
        y += ROW;

        addTogSlider("t2_vqoptimise", y, L"Auto Optimise Each Game:", config.myConfig.vectorAutoOptimizeGames, false, 2,
            [](bool on) { config.myConfig.vectorAutoOptimizeGames = on; });
        y += ROW;

        // Overall frame-rate target; Auto additionally fits detail to this budget.
        static const int kVectorTargetFps[4] = { 30, 60, 90, 120 };
        int vecFpsIdx = 1;
        for (int i = 0; i < 4; ++i)                                    // nearest offered rate to the saved value
            if (std::abs(kVectorTargetFps[i] - config.myConfig.vectorTargetFps) < std::abs(kVectorTargetFps[vecFpsIdx] - config.myConfig.vectorTargetFps))
                vecFpsIdx = i;
        addSliderRow("t2_vqfps", y, L"Target FPS:", false, 2,
            0.0f, 3.0f, (float)vecFpsIdx,
            [](float v) { return CfgFmtInt(kVectorTargetFps[std::clamp((int)std::round(v), 0, 3)]); },
            [](float v) { config.myConfig.vectorTargetFps = kVectorTargetFps[std::clamp((int)std::round(v), 0, 3)]; });
        y += ROW;

        addSliderRow("t2_vqlod", y, L"Detail Distance:", false, 2,
            0.5f, 2.0f, (float)std::clamp(config.myConfig.vectorDetailDist, 0.5L, 2.0L),
            [](float v) { return CfgFmtFloat((long double)v, 2); },
            [](float v) { config.myConfig.vectorDetailDist = (long double)std::clamp(v, 0.5f, 2.0f); });
        y += ROW;

        addSliderRow("t2_vqpart", y, L"Explosion Particles:", false, 2,
            0.25f, 1.0f, (float)std::clamp(config.myConfig.vectorParticles, 0.25L, 1.0L),
            [](float v) { return CfgFmtFloat((long double)v, 2); },
            [](float v) { config.myConfig.vectorParticles = (long double)std::clamp(v, 0.25f, 1.0f); });
        y += ROW;

        addTogSlider("t2_vqfx", y, L"Vector Effects:", config.myConfig.vectorEffects, false, 2,
            [](bool on) { config.myConfig.vectorEffects = on; });
        y += ROW;

        // INTERLEAVE: show only every 2nd line of the vector picture (the lines between stay black).  Horiz and Vert exclude each other: switching one
        // ON switches the other OFF, and its toggle slides back to show it (applies live; the vector demo reads both every frame).
        auto setToggle = [weakWin](const std::string& pfx, bool on) {
            auto w = weakWin.lock();
            if (!w) return;
            for (auto& c : w->controls) if (c.id == pfx + "_tog") c.sliderValue = on ? 1.0f : 0.0f;
        };
        addTogSlider("t2_vilh", y, L"Horiz Interleave:", config.myConfig.vectorInterleaveH, false, 2,
            [setToggle](bool on) {
                config.myConfig.vectorInterleaveH = on;
                if (on && config.myConfig.vectorInterleaveV) { config.myConfig.vectorInterleaveV = false; setToggle("t2_vilv", false); }
            });
        y += ROW;
        addTogSlider("t2_vilv", y, L"Vert Interleave:", config.myConfig.vectorInterleaveV, false, 2,
            [setToggle](bool on) {
                config.myConfig.vectorInterleaveV = on;
                if (on && config.myConfig.vectorInterleaveH) { config.myConfig.vectorInterleaveH = false; setToggle("t2_vilh", false); }
            });
        y += ROW;

        // --- Parent / child availability: a child row is greyed out and inert while its parent option is off ---
        *videoLocks = [setRowEnabled]() {
            const auto& c = config.myConfig;

            // Anti-Aliasing group
            setRowEnabled("t2_msaa",    c.antiAliasingEnabled);
            setRowEnabled("t2_msaasmp", c.antiAliasingEnabled && c.msaaEnabled);

            // Shadows
            for (const char* id : { "t2_shq", "t2_shspot", "t2_shpoint", "t2_shdist" })
                setRowEnabled(id, c.shadowsEnabled);

            // Scene reflections (Live toggle gates the Update-rate row)
            for (const char* id : { "t2_reflq", "t2_reflstr", "t2_reflblur", "t2_refllive" })
                setRowEnabled(id, c.reflectionsEnabled);
            setRowEnabled("t2_reflupd", c.reflectionsEnabled && c.reflectionLive);

            // Planar reflections
            for (const char* id : { "t2_planarq", "t2_planarstr", "t2_planardist", "t2_planarmax", "t2_planarupd" })
                setRowEnabled(id, c.planarEnabled);

            // Emission
            setRowEnabled("t2_emisint", c.emissionEnabled);

            // Manual FOV is intentionally unavailable while Auto FOV owns the
            // live vector projection.  Re-enable it as soon as Auto FOV is off.
            setRowEnabled("t2_fov", !c.autoFov);

            // Target FPS controls frame pacing for every quality level; Auto also adapts detail.
            setRowEnabled("t2_vqfps", true);
            setRowEnabled("t2_vqoptimise", c.vectorQuality == 0);
        };
        (*videoLocks)();
    }

    // ===================================================================
    // TAB 3: CONTROLS
    // ===================================================================
    {
        float y = CY;

        addSliderRow("t3_zoom", y, L"Zoom Sensitivity:", false, 3,
            0.001f, 0.050f, (float)config.myConfig.zoomSensitivity,
            [](float v) { return CfgFmtFloat((long double)v, 4); },
            [](float v) { config.myConfig.zoomSensitivity = (long double)v; });
        y += ROW;

        addSliderRow("t3_move", y, L"Move Sensitivity:", false, 3,
            0.0001f, 0.0050f, (float)config.myConfig.moveSensitivity,
            [](float v) { return CfgFmtFloat((long double)v, 5); },
            [](float v) { config.myConfig.moveSensitivity = (long double)v; });
        y += ROW;

        addSliderRow("t3_maxp", y, L"Max Pitch (deg):", false, 3,
            1.0f, 89.0f, (float)config.myConfig.maxPitch,
            [](float v) { return CfgFmtFloat((long double)std::round(v), 1); },
            [](float v) {
                float s = std::round(v);
                if (s > (float)config.myConfig.minPitch + 1.0f)
                    config.myConfig.maxPitch = (long double)s;
            });
        y += ROW;

        addSliderRow("t3_minp", y, L"Min Pitch (deg):", false, 3,
            -89.0f, 88.0f, (float)config.myConfig.minPitch,
            [](float v) { return CfgFmtFloat((long double)std::round(v), 1); },
            [](float v) {
                float s = std::round(v);
                if (s < (float)config.myConfig.maxPitch - 1.0f)
                    config.myConfig.minPitch = (long double)s;
            });
        y += ROW;

        addSliderRow("t3_jsens", y, L"Joystick Sensitivity:", false, 3,
            0.001f, 0.100f, (float)config.myConfig.joystickSensitivity,
            [](float v) { return CfgFmtFloat((long double)v, 4); },
            [](float v) { config.myConfig.joystickSensitivity = (long double)v; });
        y += ROW;

        addSliderRow("t3_jrot", y, L"Joystick Rotation:", false, 3,
            0.0001f, 0.0100f, (float)config.myConfig.joystickRotationSensitivity,
            [](float v) { return CfgFmtFloat((long double)v, 5); },
            [](float v) { config.myConfig.joystickRotationSensitivity = (long double)v; });
    }

    // ===================================================================
    // BOTTOM BUTTONS
    // ===================================================================
    const float BTM_Y = CONT_Y + CONT_H + 8.0f;

    // CLOSE — discard all changes, revert live audio, then fade out
    addButton("btn_close", WX + 10.0f, BTM_Y, 140.0f, 34.0f, L"Close", 14.0f, true,
        [this, WIN_NAME, revertCfg]() {
            soundManager.PlayImmediateSFX(SFX_ID::SFX_BEEP);
            config.myConfig = *revertCfg;
            #if CPGE_RENDER_ANGLE_SUPPORTED
                RenderAngle::Latch(revertCfg->renderAngle);                 // Close cancels a previewed Render Angle: back to the angle in use at open
            #endif
            config.applyLive();
            auto* self = this;
            const auto win = WIN_NAME;
            self->ApplyWindowFadeCallback(GUIWindowFadeType::FadeOut, 0.35f, win,
                [self, win]() { self->RemoveWindow(win); });
        }, 102);

    // SAVE — write config to disk, revert live audio to reverted state only
    // if video settings changed, show the 10-second restart notification.
    addButton("btn_save", WX + 165.0f, BTM_Y, 140.0f, 34.0f, L"Save", 14.0f, true,
        [this, WIN_NAME, needsVideoRestart]() {
            soundManager.PlayImmediateSFX(SFX_ID::SFX_BEEP);
            config.saveConfig();

            // Copy all captured vars to locals NOW, before RemoveWindow.
            // RemoveWindow destroys the GUIControl -> std::function -> this closure.
            // Any access to captured vars (this, WIN_NAME, needsVideoRestart) after
            // RemoveWindow is UB if the closure is the last owner.
            auto*       self       = this;
            const auto  win        = WIN_NAME;
            const bool  doRestart  = *needsVideoRestart;

            if (!doRestart) {
                self->ApplyWindowFadeCallback(GUIWindowFadeType::FadeOut, 0.35f, win,
                    [self, win]() { self->RemoveWindow(win); });
                return;
            }

            // Build 3D notification window BEFORE closing config window so we never
            // access closure captures after RemoveWindow.
            const std::string NOTIFY_WIN = "restart_notify";
#if defined(__USE_OPENGL__)
            const float NW = 420.0f, NH = 188.0f;
#else
            const float NW = 440.0f, NH = 188.0f;
#endif
            const float NX = (static_cast<float>(self->myRenderer->iOrigWidth)  - NW) / 2.0f;
            const float NY = (static_cast<float>(self->myRenderer->iOrigHeight) - NH) / 2.0f;

            // Solid dark background so controls render correctly.
            // onCustomRender only draws the bevel border + titlebar area on top.
            self->CreateMyWindow(NOTIFY_WIN, GUIWindowType::Dialog,
                Vector2(NX, NY), Vector2(NW, NH),
                MyColor(18, 20, 32, 252), int(BlitObj2DIndexType::NONE));

            auto nw = self->GetWindow(NOTIFY_WIN);
            if (!nw) { RemoveWindow(win); return; }
            nw->isModal = true;

            // Message
            {
                GUIControl c;
                c.type = GUIControlType::TextArea;  c.id = "n_msg";
                c.position = Vector2(NX + 14.0f, NY + TITLEBAR_HEIGHT + 16.0f);
                c.size     = Vector2(NW - 28.0f, 26.0f);
                c.bgColor  = MyColor(0, 0, 0, 0);
                c.hoverColor = MyColor(0, 0, 0, 0);
                c.bgTextureId = c.bgTextureHoverId = int(BlitObj2DIndexType::NONE);
                c.txtColor = MyColor(205, 205, 210, 255);
                c.label = L"Video settings saved. A restart is required to apply them.";
                c.lblFontSize = 13.0f;  c.isVisible = true;
                nw->AddControl(c);
            }
            // Countdown label (updated by background thread)
            {
                GUIControl c;
                c.type = GUIControlType::TextArea;  c.id = "n_countdown";
                c.position = Vector2(NX + 14.0f, NY + TITLEBAR_HEIGHT + 50.0f);
                c.size     = Vector2(NW - 28.0f, 26.0f);
                c.bgColor  = MyColor(0, 0, 0, 0);
                c.hoverColor = MyColor(0, 0, 0, 0);
                c.bgTextureId = c.bgTextureHoverId = int(BlitObj2DIndexType::NONE);
                c.txtColor = MyColor(255, 218, 75, 255);
                c.label = L"Restarting automatically in 30 seconds...";
                c.lblFontSize = 13.0f;  c.isVisible = true;
                nw->AddControl(c);
            }

            auto restartDone = std::make_shared<std::atomic<bool>>(false);

            const float N_BTN_Y = NY + TITLEBAR_HEIGHT + 100.0f;

            // Restart Now button
            {
                GUIControl c;
                c.type = GUIControlType::Button;  c.id = "n_btn_now";
                c.position = Vector2(NX + 14.0f, N_BTN_Y);
                c.size     = Vector2(168.0f, 34.0f);
                c.bgColor  = MyColor(20, 20, 35, 102);
                c.hoverColor = MyColor(60, 60, 90, 255);
                c.bgTextureId = c.bgTextureHoverId = int(BlitObj2DIndexType::IMG_BUTTONUP1);
                c.txtColor = MyColor(215, 215, 215, 255);
                c.bold = true;
                c.label = L"Restart Now";  c.lblFontSize = 13.0f;  c.isVisible = true;
                c.onMouseBtnDown = [self, NOTIFY_WIN, restartDone]() {
                    if (restartDone->exchange(true)) return;
                    soundManager.PlayImmediateSFX(SFX_ID::SFX_BEEP);
                    self->ApplyWindowFadeCallback(GUIWindowFadeType::FadeOut, 0.35f, NOTIFY_WIN,
                        [self, NOTIFY_WIN]() {
                            self->RemoveWindow(NOTIFY_WIN);
                            SpawnRelaunchForConfiguredRenderer();       // BEFORE closing: it must outlive this process
                            threadManager.threadVars.bIsShuttingDown.store(true);
                        #if defined(PLATFORM_WINDOWS)
                            PostMessage(hwnd, WM_CLOSE, 0, 0);
                        #else
                            // Linux: no window message — the main loop exits on the quit flag.
                            g_cpgeQuitRequested.store(true);
                        #endif
                        });
                };
                nw->AddControl(c);
            }
            // Cancel Restart button
            {
                GUIControl c;
                c.type = GUIControlType::Button;  c.id = "n_btn_cancel";
                c.position = Vector2(NX + 196.0f, N_BTN_Y);
                c.size     = Vector2(168.0f, 34.0f);
                c.bgColor  = MyColor(20, 20, 35, 102);
                c.hoverColor = MyColor(60, 60, 90, 255);
                c.bgTextureId = c.bgTextureHoverId = int(BlitObj2DIndexType::IMG_BUTTONUP1);
                c.txtColor = MyColor(215, 215, 215, 255);
                c.bold = true;
                c.label = L"Cancel Restart";  c.lblFontSize = 13.0f;  c.isVisible = true;
                c.onMouseBtnDown = [self, NOTIFY_WIN, restartDone]() {
                    restartDone->store(true);
                    soundManager.PlayImmediateSFX(SFX_ID::SFX_BEEP);
                    self->ApplyWindowFadeCallback(GUIWindowFadeType::FadeOut, 0.35f, NOTIFY_WIN,
                        [self, NOTIFY_WIN]() { self->RemoveWindow(NOTIFY_WIN); });
                };
                nw->AddControl(c);
            }

            // 3D window frame + solid gradient titlebar drawn by onCustomRender.
            // weakNotify lets the lambda read m_fadeAlpha so the chrome fades with the window.
            const float kNTH = TITLEBAR_HEIGHT;
            std::weak_ptr<GUIWindow> weakNotify = nw;
            nw->onCustomRender = [weakNotify, NX, NY, NW, NH, kNTH](Renderer* r2) {
                auto nwin = weakNotify.lock();
                const float fa2 = nwin ? nwin->m_fadeAlpha : 1.0f;
                auto sc2 = [fa2](uint8_t a) -> uint8_t {
                    return (uint8_t)((float)a * fa2);
                };
                // ── OUTER RAISED BEVEL BORDER ──
                r2->DrawRectangle(Vector2(NX, NY), Vector2(NW, 1.0f),
                    MyColor(95, 105, 145, sc2(240)), true);
                r2->DrawRectangle(Vector2(NX, NY), Vector2(1.0f, NH),
                    MyColor(88, 98, 138, sc2(228)), true);
                r2->DrawRectangle(Vector2(NX, NY + NH - 1.0f), Vector2(NW, 1.0f),
                    MyColor(4, 5, 10, sc2(240)), true);
                r2->DrawRectangle(Vector2(NX + NW - 1.0f, NY), Vector2(1.0f, NH),
                    MyColor(4, 5, 10, sc2(240)), true);
                // Inner bevel
                r2->DrawRectangle(Vector2(NX + 1.0f, NY + 1.0f), Vector2(NW - 2.0f, 1.0f),
                    MyColor(68, 78, 112, sc2(200)), true);
                r2->DrawRectangle(Vector2(NX + 1.0f, NY + 1.0f), Vector2(1.0f, NH - 2.0f),
                    MyColor(62, 72, 105, sc2(185)), true);
                r2->DrawRectangle(Vector2(NX + 1.0f, NY + NH - 2.0f), Vector2(NW - 2.0f, 1.0f),
                    MyColor(8, 9, 16, sc2(220)), true);
                r2->DrawRectangle(Vector2(NX + NW - 2.0f, NY + 1.0f), Vector2(1.0f, NH - 2.0f),
                    MyColor(8, 9, 16, sc2(220)), true);

                // ── SMOOTH GRADIENT TITLEBAR ──
                {
                    struct GStop2 { float t, r, g, b, a; };
                    static const GStop2 kStops2[] = {
                        {0.00f, 162.f, 205.f, 255.f, 210.f},
                        {0.15f, 110.f, 165.f, 248.f, 220.f},
                        {0.35f,  62.f, 110.f, 218.f, 230.f},
                        {0.55f,  28.f,  58.f, 148.f, 240.f},
                        {0.75f,  12.f,  24.f,  72.f, 248.f},
                        {1.00f,   4.f,   6.f,  22.f, 255.f},
                    };
                    const int nS2   = (int)(sizeof(kStops2) / sizeof(kStops2[0]));
                    const float tbH = kNTH - 2.0f;
                    const int kRows = std::max(1, (int)tbH);
                    for (int row = 0; row < kRows; ++row) {
                        float t = (kRows > 1) ? (float)row / (float)(kRows - 1) : 0.f;
                        float cr = 4.f, cg = 6.f, cb = 22.f, ca = 255.f;
                        for (int si = 0; si < nS2 - 1; ++si) {
                            if (t >= kStops2[si].t && t <= kStops2[si + 1].t) {
                                float denom = kStops2[si + 1].t - kStops2[si].t;
                                float u = (denom > 0.f) ? (t - kStops2[si].t) / denom : 0.f;
                                cr = kStops2[si].r + u * (kStops2[si + 1].r - kStops2[si].r);
                                cg = kStops2[si].g + u * (kStops2[si + 1].g - kStops2[si].g);
                                cb = kStops2[si].b + u * (kStops2[si + 1].b - kStops2[si].b);
                                ca = kStops2[si].a + u * (kStops2[si + 1].a - kStops2[si].a);
                                break;
                            }
                        }
                        r2->DrawRectangle(Vector2(NX + 2.0f, NY + 2.0f + (float)row),
                            Vector2(NW - 4.0f, 1.0f),
                            MyColor((uint8_t)cr, (uint8_t)cg, (uint8_t)cb, sc2((uint8_t)ca)), true);
                    }
                }
                // Divider
                r2->DrawRectangle(Vector2(NX + 2.0f, NY + kNTH - 1.0f),
                    Vector2(NW - 4.0f, 1.0f), MyColor(2, 3, 8, sc2(255)), true);
                r2->DrawRectangle(Vector2(NX + 2.0f, NY + kNTH),
                    Vector2(NW - 4.0f, 1.0f), MyColor(48, 55, 85, sc2(180)), true);

                // Title text
                r2->DrawMyTextCentered(L"Video Settings - Restart Required",
                    Vector2(NX + 2.0f, NY + 2.0f),
                    MyColor(255, 82, 82, sc2(255)), 13.0f,
                    NW - 4.0f, kNTH - 2.0f, true);
            };

            // Fade the notify window in from transparent.
            self->ApplyWindowFade(GUIWindowFadeType::FadeIn, 0.35f, NOTIFY_WIN);

            // Fade out the config window, then close it.
            self->ApplyWindowFadeCallback(GUIWindowFadeType::FadeOut, 0.35f, win,
                [self, win]() { self->RemoveWindow(win); });

            // Countdown thread — captures self and NOTIFY_WIN by value from the stack
            std::thread([self, NOTIFY_WIN, restartDone]() {
                for (int s = 30; s > 0; --s) {
                    if (restartDone->load()) return;
                    if (auto w = self->GetWindow(NOTIFY_WIN)) {
                        for (auto& c : w->controls) {
                            if (c.id == "n_countdown") {
                                c.label = L"Restarting automatically in "
                                        + std::to_wstring(s) + L" seconds...";
                                break;
                            }
                        }
                    }
                    std::this_thread::sleep_for(std::chrono::seconds(1));
                }
                if (restartDone->exchange(true)) return;
                // Fade out then restart — callback fires on the render thread so no sleep.
                self->ApplyWindowFadeCallback(GUIWindowFadeType::FadeOut, 0.35f, NOTIFY_WIN,
                    [self, NOTIFY_WIN]() {
                        self->RemoveWindow(NOTIFY_WIN);
                        SpawnRelaunchForConfiguredRenderer();           // BEFORE closing: it must outlive this process
                        threadManager.threadVars.bIsShuttingDown.store(true);
                    #if defined(PLATFORM_WINDOWS)
                        PostMessage(hwnd, WM_CLOSE, 0, 0);
                    #else
                        // Linux: no window message — the main loop exits on the quit flag.
                        g_cpgeQuitRequested.store(true);
                    #endif
                    });
            }).detach();
        }, 102);

    // RESTART GAME — saves config, fades the window out, then restarts
    addButton("btn_restart", WX + 320.0f, BTM_Y, 170.0f, 34.0f, L"Restart Game", 13.0f, true,
        [this, WIN_NAME]() {
            soundManager.PlayImmediateSFX(SFX_ID::SFX_BEEP);
            config.saveConfig();
            auto* self = this;
            const auto win = WIN_NAME;
            self->ApplyWindowFadeCallback(GUIWindowFadeType::FadeOut, 0.35f, win,
                [self, win]() {
                    self->RemoveWindow(win);
                    SpawnRelaunchForConfiguredRenderer();               // BEFORE closing: it must outlive this process
                    threadManager.threadVars.bIsShuttingDown.store(true);
                #if defined(PLATFORM_WINDOWS)
                    PostMessage(hwnd, WM_CLOSE, 0, 0);
                #else
                    // Linux: no window message — the main loop exits on the quit flag.
                    g_cpgeQuitRequested.store(true);
                #endif
                });
        }, 102);

    // RESET ANGLE - only while the picture is rotated (Render Angle 90 / 180 / 270 in use or just chosen): puts the angle back to
    // 0 (normal), saves and restarts, so the original display can always be restored in one click.  The same reset is on the keyboard
    // as Ctrl+Shift+Alt+0 (main.cpp) for when the pointer cannot reach this button.
#if CPGE_RENDER_ANGLE_SUPPORTED
    if (RenderAngle::Get() != 0 || config.myConfig.renderAngle != 0)
    {
        addButton("btn_angle0", WX + 500.0f, BTM_Y, 110.0f, 34.0f, L"Reset Angle", 13.0f, true,
            [this, WIN_NAME]() {
                soundManager.PlayImmediateSFX(SFX_ID::SFX_BEEP);
                auto* self = this;
                const auto win = WIN_NAME;
                self->ApplyWindowFadeCallback(GUIWindowFadeType::FadeOut, 0.35f, win,
                    [self, win]() {
                        self->RemoveWindow(win);
                        RenderAngleResetAndRestart();
                    });
            }, 102);
    }
#endif

#if defined(__USE_OPENGL__) || defined(__USE_VULKAN__)
    for (auto& c : configWindow->controls) {
        if (c.type == GUIControlType::Button &&
            (c.id == "btn_close" || c.id == "btn_save" || c.id == "btn_restart" || c.id == "btn_angle0"))
            c.bold = true;
    }
#endif

    // ===================================================================
    // Activate tab 0
    // ===================================================================
    doSwitchTab(0);

    // ===================================================================
    // Clip rect + clipContent — marks all tab content controls so
    // GUIWindow::Render() scissors them inside the bevel box via
    // renderer PushClipRect (D2D / glScissor).  This must run AFTER
    // all controls are added so the container/titlebar/tab-buttons
    // are NOT flagged (they render outside the clip region).
    // ===================================================================
    for (auto& c : configWindow->controls) {
        if (c.id.size() >= 3 && c.id[0] == 't' &&
            std::isdigit(static_cast<unsigned char>(c.id[1])) && c.id[2] == '_')
            c.clipContent = true;
    }
    configWindow->m_hasClip  = true;
    // MEASURED SCROLL RANGE: every tab's content height = the bottom of its lowest control (ids "tN_...") below the content top, plus a
    // little padding.  Controls are still at their unscrolled positions here.  Taking the max with the estimate keeps any deliberate extra space.
    for (const auto& c : configWindow->controls)
        if (c.id.size() >= 3 && c.id[0] == 't' && c.id[2] == '_')
        {
            const int t = c.id[1] - '0';
            if (t >= 0 && t < 5)
                (*tabContentH)[t] = std::max((*tabContentH)[t], c.position.y + c.size.y - CONT_Y + 16.0f);
        }

    configWindow->m_clipPos  = Vector2(WX, CONT_Y + 4.0f);
    configWindow->m_clipSize = Vector2(WW, CONT_H - 9.0f);

    // ===================================================================
    // SCROLLBAR — drawn on top of all controls via onCustomRender.
    // Track position per spec: y+3, x−3, height−4 relative to content area.
    // Thumb height is proportional to visible / total content height.
    // When the active tab's content fits the visible area the thumb fills
    // the full track (inactive appearance).
    // ===================================================================
    {
        // SCROLL_H is the only scrollbar dimension not derivable from the window position.
        // All X/Y positions are computed live inside the lambdas from weakWin->position.
        const float SCROLL_H = CONT_H - 11.0f;   // −8 baseline then −3 per spec

        // onPreRender: draw the drop shadow BEFORE the window background so it
        // appears behind the window body and all controls.
        configWindow->onPreRender = [weakWin](Renderer* r) {
            auto w = weakWin.lock();
            if (!w) return;
            const float fa = w->m_fadeAlpha;
            r->DrawRectangle(
                Vector2(w->position.x + 6.0f, w->position.y + 8.0f),
                Vector2(w->size.x, w->size.y),
                MyColor(0, 0, 0, (uint8_t)(95.0f * fa)), true);
        };

        // onCustomRender: all positions derived from weakWin at render time so that
        // window dragging keeps titlebar, circle button, and scrollbar in sync.
        // The game screen size the window was last centred on.  A live Render Angle change turns the screen (portrait <-> landscape), so the
        // window is re-centred on the new screen the first frame the renderer reports it - otherwise it could hang off the edge.
        auto cfgLastScreen = std::make_shared<std::pair<int, int>>(0, 0);
        configWindow->onCustomRender = [weakWin, actTab, tabScrollY, tabContentH,
                                         CFG_SCROLL_W, SCROLL_H, lastScrollClick, cfgLastScreen, anglePv, angleRevert](Renderer* r) {
            auto w = weakWin.lock();
            if (!w) return;
            // ---- Render Angle confirmation: 5 s look, then a 30 s "keep?" countdown that reverts on its own (see CfgAnglePreview) ----
            {
                int ph = anglePv->phase.load();
                long long el = CfgNowMs() - anglePv->t0Ms.load();
                if (ph == 1 && el >= kCfgAngleLookMs) { anglePv->t0Ms = CfgNowMs(); anglePv->phase = 2; ph = 2; el = 0; }
                if (ph == 2 && el >= kCfgAngleConfirmMs) { angleRevert(); ph = 0; }
                std::wstring txt;
                if (ph == 1) txt = L"New angle - have a look ... " + std::to_wstring((kCfgAngleLookMs - el + 999) / 1000) + L" s";
                else if (ph == 2) txt = L"Keep this angle?  Reverting in " + std::to_wstring((kCfgAngleConfirmMs - el + 999) / 1000) + L" s";
                const float contTop = w->position.y + TITLEBAR_HEIGHT + 26.0f;
                for (auto& c : w->controls)
                {
                    const bool isCd = (c.id == "t2_rang_cd"), isBtn = (c.id == "t2_rang_keep" || c.id == "t2_rang_back");
                    if (!isCd && !isBtn) continue;
                    const bool inView = (c.position.y + c.size.y > contTop) && (c.position.y < contTop + 370.0f);     // inside the scrolled content area
                    c.isVisible = (*actTab == 2) && inView && (isCd ? ph != 0 : ph == 2);
                    if (isCd) c.label = txt;
                }
            }
            if (r && r->iOrigWidth > 0 && r->iOrigHeight > 0 && (r->iOrigWidth != cfgLastScreen->first || r->iOrigHeight != cfgLastScreen->second))
            {
                if (cfgLastScreen->first > 0)                                // not the first frame: the screen really changed shape
                {
                    const Vector2 target((std::max)(0.0f, (static_cast<float>(r->iOrigWidth)  - w->size.x) * 0.5f),
                                         (std::max)(0.0f, (static_cast<float>(r->iOrigHeight) - w->size.y) * 0.5f));
                    const Vector2 delta = target - w->position;
                    w->position = target;
                    for (auto& c : w->controls) c.position += delta;        // the controls hold screen positions (see MoveWindow)
                    w->m_clipPos += delta;                                   // and so does the content clip rectangle
                }
                *cfgLastScreen = { r->iOrigWidth, r->iOrigHeight };
            }

            // const, not constexpr: `const float` is not usable in a constant
            // expression on GCC (MSVC accepts it as an extension).
            const float kTH   = TITLEBAR_HEIGHT;
            constexpr float kVisH = 370.0f;
            const float wx  = w->position.x;
            const float wy  = w->position.y;
            const float ww  = w->size.x;
            const float wh  = w->size.y;
            const float anim = static_cast<float>(GetTickCount64()) * 0.001f;

            // Fade-alpha scaler — applied to every alpha value so the chrome
            // (titlebar, close button, scrollbar) tracks the window fade.
            const float fa = w->m_fadeAlpha;
            auto sc = [fa](uint8_t a) -> uint8_t {
                return (uint8_t)((float)a * fa);
            };

            // Vector-style animated telemetry field.  It is intentionally a
            // bounded set of thin 2D strokes (no allocations) so the chrome
            // remains inexpensive even while the Video tab is scrolling.
            const float sweep = std::fmod(anim * 52.0f, ww + 180.0f) - 90.0f;
            for (int row = 0; row < 9; ++row) {
                const float yy = wy + kTH + 31.0f + row * 43.0f;
                const float phase = std::sin(anim * 1.7f + row * 0.9f) * 0.5f + 0.5f;
                r->DrawLine(wx + 5.0f, yy, wx + ww - 18.0f, yy,
                    MyColor(34, 88, 135, sc(static_cast<uint8_t>(18.0f + phase * 18.0f))), 1.0f, true);
            }
            r->DrawLine(wx + sweep, wy + kTH + 2.0f, wx + sweep + 78.0f, wy + wh - 10.0f,
                MyColor(70, 190, 255, sc(42)), 1.0f, true);

            // GROUP SEPARATORS of the Video tab: a dim rule under every group title with a bright pulse travelling along it (a sharp leading edge and a long fading tail; each group is a little
            // out of step with the next) and a pulsing gold diamond at the right end.  Found through the "t2_sepN_lbl" title controls, so the bars follow the scrolling and are skipped while
            // scrolled out of the content area.  About 16 short lines per group: bounded, no allocation.
            if (*actTab == 2) {
                const float contTop = wy + kTH + 26.0f, contBot = contTop + kVisH, xr = wx + ww - CFG_SCROLL_W - 14.0f;
                int sepIdx = 0;
                for (const auto& c : w->controls) {
                    if (c.id.compare(0, 6, "t2_sep") != 0) continue;
                    const int n = sepIdx++;
                    const float by = c.position.y + c.size.y - 3.0f, x0 = c.position.x, span = xr - x0;
                    if (by < contTop + 2.0f || by > contBot - 2.0f || span < 20.0f) continue;
                    r->DrawLine(x0, by, xr, by, MyColor(40, 110, 170, sc(110)), 1.0f, true);                       // the rule
                    const float head = std::fmod(anim * 0.40f + static_cast<float>(n) * 0.173f, 1.25f) - 0.125f;      // the pulse's position across the bar (0..1, overshooting both ends)
                    constexpr int kSeg = 16;
                    for (int s = 0; s < kSeg; ++s) {
                        const float u = (static_cast<float>(s) + 0.5f) / static_cast<float>(kSeg), d = head - u;
                        const float a = (d >= 0.0f) ? std::exp(-d * 6.0f) : std::exp(d * 30.0f);                  // fading tail behind the head, a sharp edge in front of it
                        if (a < 0.05f) continue;
                        const float xa = x0 + span * (static_cast<float>(s) / static_cast<float>(kSeg)), xb = x0 + span * (static_cast<float>(s + 1) / static_cast<float>(kSeg));
                        r->DrawLine(xa, by, xb, by,
                            MyColor(static_cast<uint8_t>(70.0f + 185.0f * a * a), static_cast<uint8_t>(190.0f + 65.0f * a), 255, sc(static_cast<uint8_t>(255.0f * a))), 2.5f, true);
                    }
                    const float pul = 0.5f + 0.5f * std::sin(anim * 3.0f + static_cast<float>(n));
                    const MyColor cap(255, 220, 90, sc(static_cast<uint8_t>(120.0f + 120.0f * pul)));
                    constexpr float cs = 3.5f;
                    r->DrawLine(xr - cs, by, xr, by - cs, cap, 1.5f, true); r->DrawLine(xr, by - cs, xr + cs, by, cap, 1.5f, true);
                    r->DrawLine(xr + cs, by, xr, by + cs, cap, 1.5f, true); r->DrawLine(xr, by + cs, xr - cs, by, cap, 1.5f, true);
                }
            }

            // Vector windows own their entire chrome.  Keep the legacy
            // rectangle implementation below for non-vector callers, but do
            // not draw it for Configuration: this path is the complete
            // vector frame, tabs, close glyph and scrollbar.
            if (w->IsVectorWindow()) {
                const float pulse = 0.5f + 0.5f * std::sin(anim * 2.4f);
                const MyColor neon(60, 205, 255, sc(static_cast<uint8_t>(110.0f + pulse * 120.0f)));
                r->DrawLine(wx, wy, wx + ww, wy, neon, 3.0f, true);
                r->DrawLine(wx, wy + wh, wx + ww, wy + wh, neon, 3.0f, true);
                r->DrawLine(wx, wy, wx, wy + wh, neon, 3.0f, true);
                r->DrawLine(wx + ww, wy, wx + ww, wy + wh, neon, 3.0f, true);
                r->DrawLine(wx + 2.0f, wy + kTH, wx + ww - 2.0f, wy + kTH,
                    MyColor(90, 155, 220, sc(180)), 1.0f, true);
                // Travelling perimeter energy: each segment fades with a
                // phase offset, making the frame feel alive without flashing.
                constexpr int kBorderSegs = 12;
                for (int seg = 0; seg < kBorderSegs; ++seg) {
                    const float phase = anim * 1.8f + static_cast<float>(seg) * 0.72f;
                    const float glow = 0.5f + 0.5f * std::sin(phase);
                    const uint8_t a = sc(static_cast<uint8_t>(55.0f + glow * 170.0f));
                    const MyColor edgeCol(70, static_cast<uint8_t>(155.0f + glow * 80.0f), 255, a);
                    const float u0 = static_cast<float>(seg) / kBorderSegs;
                    const float u1 = static_cast<float>(seg + 1) / kBorderSegs;
                    r->DrawLine(wx + ww * u0, wy, wx + ww * u1, wy, edgeCol, 2.5f, true);
                    r->DrawLine(wx + ww * u0, wy + wh, wx + ww * u1, wy + wh, edgeCol, 2.5f, true);
                    r->DrawLine(wx, wy + wh * u0, wx, wy + wh * u1, edgeCol, 2.5f, true);
                    r->DrawLine(wx + ww, wy + wh * u0, wx + ww, wy + wh * u1, edgeCol, 2.5f, true);
                }
                // The title is centred in the full titlebar; the close glyph
                // occupies the edge but does not bias the heading left.
                MyVectorText::DrawBanner(*r, L"SYSTEM CONFIGURATION", wx + ww * 0.5f,
                    wy + kTH * 0.52f, 11.0f, MyColor(226, 245, 255, sc(230)), anim, 100.0f);

                const float closeX = wx + ww - 25.0f, closeY = wy + 5.0f;
                r->DrawRectangle(Vector2(closeX, closeY), Vector2(20.0f, 18.0f),
                    MyColor(75, 18, 42, sc(220)), true);
                r->DrawLine(closeX + 5.0f, closeY + 4.0f, closeX + 15.0f, closeY + 14.0f, neon, 1.5f, true);
                r->DrawLine(closeX + 15.0f, closeY + 4.0f, closeX + 5.0f, closeY + 14.0f, neon, 1.5f, true);

                const float tabW = ww / static_cast<float>(kCfgTabCount);
                const float tabX = wx + static_cast<float>(*actTab) * tabW;
                r->DrawLine(tabX + 4.0f, wy + kTH + 25.0f, tabX + tabW - 4.0f,
                    wy + kTH + 25.0f, MyColor(255, 220, 80, sc(230)), 2.0f, true);

                const float contY = wy + kTH + 26.0f, scrollX = wx + ww - CFG_SCROLL_W - 7.0f;
                const float scrollY = contY + 5.0f, scrollH = SCROLL_H;
                const float contentH = (*tabContentH)[*actTab], maxS = std::max(0.0f, contentH - 370.0f);
                const float thumbH = maxS > 0.0f ? std::max(24.0f, scrollH * (370.0f / contentH)) : scrollH - 4.0f;
                const float thumbY = maxS > 0.0f ? scrollY + 1.0f + (scrollH - 2.0f - thumbH) * ((*tabScrollY)[*actTab] / maxS) : scrollY + 2.0f;
                r->DrawRectangle(Vector2(scrollX, scrollY), Vector2(CFG_SCROLL_W, scrollH), MyColor(7, 18, 34, sc(220)), true);
                r->DrawRectangle(Vector2(scrollX + 2.0f, thumbY), Vector2(CFG_SCROLL_W - 4.0f, thumbH),
                    MyColor(36, 120, 190, sc(maxS > 0.0f ? 230 : 120)), true);
                r->DrawLine(scrollX + 2.0f, thumbY, scrollX + CFG_SCROLL_W - 2.0f, thumbY,
                    MyColor(142, 235, 255, sc(210)), 1.0f, true);
                return;
            }

            // ── SMOOTH GRADIENT TITLEBAR (per-pixel linear interpolation, 1px bands) ──
            {
                struct GStop { float t, r, g, b, a; };
                static const GStop kStops[] = {
                    {0.00f, 195.f, 225.f, 255.f, 200.f},   // top: bright glass cap
                    {0.06f, 162.f, 205.f, 255.f, 210.f},   // near-white sheen
                    {0.12f, 125.f, 178.f, 255.f, 218.f},   // sky-blue highlight
                    {0.25f,  95.f, 148.f, 245.f, 225.f},   // royal blue
                    {0.38f,  68.f, 108.f, 210.f, 232.f},   // mid-blue
                    {0.50f,  42.f,  68.f, 158.f, 238.f},   // cobalt
                    {0.62f,  22.f,  35.f,  95.f, 245.f},   // dark navy
                    {0.74f,  10.f,  16.f,  50.f, 248.f},   // deep navy
                    {0.85f,   6.f,   8.f,  28.f, 252.f},   // near-black navy
                    {1.00f,   2.f,   3.f,  12.f, 255.f},   // bottom shadow
                };
                const int nS    = (int)(sizeof(kStops) / sizeof(kStops[0]));
                const int kRows = std::max(1, (int)kTH);
                for (int row = 0; row < kRows; ++row) {
                    float t = (kRows > 1) ? (float)row / (float)(kRows - 1) : 0.f;
                    float cr = 2.f, cg = 3.f, cb = 12.f, ca = 255.f;
                    for (int si = 0; si < nS - 1; ++si) {
                        if (t >= kStops[si].t && t <= kStops[si + 1].t) {
                            float denom = kStops[si + 1].t - kStops[si].t;
                            float u = (denom > 0.f) ? (t - kStops[si].t) / denom : 0.f;
                            cr = kStops[si].r + u * (kStops[si + 1].r - kStops[si].r);
                            cg = kStops[si].g + u * (kStops[si + 1].g - kStops[si].g);
                            cb = kStops[si].b + u * (kStops[si + 1].b - kStops[si].b);
                            ca = kStops[si].a + u * (kStops[si + 1].a - kStops[si].a);
                            break;
                        }
                    }
                    r->DrawRectangle(Vector2(wx, wy + (float)row), Vector2(ww, 1.0f),
                        MyColor((uint8_t)cr, (uint8_t)cg, (uint8_t)cb, sc((uint8_t)ca)), true);
                }
            }
            // Top edge glass line
            r->DrawRectangle(Vector2(wx + 1.0f, wy + 1.0f), Vector2(ww - 2.0f, 1.0f),
                MyColor(220, 240, 255, sc(120)), true);
            // Bottom edge hard divider
            r->DrawRectangle(Vector2(wx, wy + kTH - 1.0f), Vector2(ww, 1.0f),
                MyColor(2, 3, 10, sc(255)), true);
            // Outer raised bevel on titlebar edges
            r->DrawRectangle(Vector2(wx, wy), Vector2(ww, 1.0f),
                MyColor(110, 125, 165, sc(230)), true);
            r->DrawRectangle(Vector2(wx, wy), Vector2(1.0f, kTH),
                MyColor(100, 118, 158, sc(220)), true);
            r->DrawRectangle(Vector2(wx + ww - 1.0f, wy), Vector2(1.0f, kTH),
                MyColor(4, 5, 14, sc(220)), true);

            // Animated 45-degree corner ticks make the window read as vector
            // instrumentation rather than a conventional rectangular dialog.
            const float pulse = 0.5f + 0.5f * std::sin(anim * 2.4f);
            const MyColor tick(65, 210, 255, sc(static_cast<uint8_t>(90.0f + pulse * 120.0f)));
            const float tickL = 18.0f;
            r->DrawLine(wx + 2.0f, wy + 2.0f, wx + 2.0f + tickL, wy + 2.0f + tickL, tick, 1.5f, true);
            r->DrawLine(wx + ww - 2.0f, wy + 2.0f, wx + ww - 2.0f - tickL, wy + 2.0f + tickL, tick, 1.5f, true);

            // Title text — left-aligned, vertically centred, 16pt pseudo-bold
            {
                constexpr float kTitleFS = 16.0f;
                const float tbTextY = wy + (kTH - kTitleFS * 1.1f) * 0.5f;
                r->DrawMyText(L"System Configuration",
                    Vector2(wx + 9.0f, tbTextY-3), MyColor(22, 22, 22, sc(160)), kTitleFS);
                r->DrawMyText(L"System Configuration",
                    Vector2(wx + 8.0f, tbTextY-4), MyColor(255, 228, 90, sc(255)), kTitleFS);
                // A small animated vector-stroke signature sits in the glass
                // header; the regular title remains as a backend-safe label.
                MyVectorText::DrawBanner(*r, L"CONFIG", wx + ww * 0.52f, wy + kTH * 0.52f,
                    9.0f, MyColor(110, 220, 255, sc(150)), anim, 100.0f);
            }

            // ── RECTANGULAR CLOSE BUTTON ──────────────────────────────────
            const float clBtnW = 22.0f;
            const float clBtnH = kTH - 4.0f;
            const float clBtnX = wx + ww - clBtnW - 3.0f;
            const float clBtnY = wy + 2.0f;

            // Button drop shadow
            r->DrawRectangle(Vector2(clBtnX + 1.5f, clBtnY + 1.5f), Vector2(clBtnW, clBtnH),
                MyColor(0, 0, 0, sc(105)), true);
            // Button body base (dark red)
            r->DrawRectangle(Vector2(clBtnX, clBtnY), Vector2(clBtnW, clBtnH),
                MyColor(165, 30, 26, sc(255)), true);
            // Upper half brighter
            r->DrawRectangle(Vector2(clBtnX, clBtnY), Vector2(clBtnW, std::floor(clBtnH * 0.50f)),
                MyColor(210, 52, 46, sc(255)), true);
            // Top glass line
            r->DrawRectangle(Vector2(clBtnX + 1.0f, clBtnY + 1.0f), Vector2(clBtnW - 2.0f, 1.0f),
                MyColor(255, 165, 158, sc(88)), true);
            // Raised outer bevel
            r->DrawRectangle(Vector2(clBtnX, clBtnY), Vector2(clBtnW, 1.0f),
                MyColor(228, 88, 82, sc(220)), true);
            r->DrawRectangle(Vector2(clBtnX, clBtnY), Vector2(1.0f, clBtnH),
                MyColor(218, 78, 72, sc(200)), true);
            r->DrawRectangle(Vector2(clBtnX, clBtnY + clBtnH - 1.0f), Vector2(clBtnW, 1.0f),
                MyColor(78, 10, 8, sc(220)), true);
            r->DrawRectangle(Vector2(clBtnX + clBtnW - 1.0f, clBtnY), Vector2(1.0f, clBtnH),
                MyColor(78, 10, 8, sc(220)), true);
            // Bold "X" symbol centred
            r->DrawMyTextCentered(L"X",
                Vector2(clBtnX, clBtnY), MyColor(255, 228, 220, sc(255)), 13.0f,
                clBtnW, clBtnH, true);

            // ── SCROLLBAR ─────────────────────────────────────────────────
            const float contY   = wy + kTH + 26.0f;
            const float scrollX = wx + ww - CFG_SCROLL_W - 7.0f;
            const float scrollY = contY + 5.0f;

            // Selected tab receives a moving vector highlight after the
            // retained controls have rendered, keeping the effect in sync
            // with the active settings page without changing hit testing.
            const float tabW = ww / static_cast<float>(kCfgTabCount);
            const float tabX = wx + static_cast<float>(*actTab) * tabW;
            const float tabGlow = 0.55f + 0.45f * std::sin(anim * 3.0f);
            r->DrawLine(tabX + 4.0f, wy + kTH + 25.0f, tabX + tabW - 4.0f, wy + kTH + 25.0f,
                MyColor(255, 220, 80, sc(static_cast<uint8_t>(110.0f + tabGlow * 120.0f))), 2.0f, true);

            int   t         = *actTab;
            float contentH  = (*tabContentH)[t];
            float scrollOff = (*tabScrollY)[t];
            float maxS      = std::max(0.0f, contentH - kVisH);
            const bool hasScroll = (maxS > 0.0f);

            // Track outer background
            r->DrawRectangle(Vector2(scrollX, scrollY),
                Vector2(CFG_SCROLL_W, SCROLL_H), MyColor(12, 14, 22, sc(245)), true);
            // Track sunken bevel (top-left dark, bottom-right light)
            r->DrawRectangle(Vector2(scrollX, scrollY),
                Vector2(CFG_SCROLL_W, 1.0f), MyColor(4, 5, 12, sc(230)), true);
            r->DrawRectangle(Vector2(scrollX, scrollY),
                Vector2(1.0f, SCROLL_H), MyColor(4, 5, 12, sc(230)), true);
            r->DrawRectangle(Vector2(scrollX, scrollY + SCROLL_H - 1.0f),
                Vector2(CFG_SCROLL_W, 1.0f), MyColor(62, 68, 92, sc(200)), true);
            r->DrawRectangle(Vector2(scrollX + CFG_SCROLL_W - 1.0f, scrollY),
                Vector2(1.0f, SCROLL_H), MyColor(62, 68, 92, sc(200)), true);
            // Inner trough
            r->DrawRectangle(Vector2(scrollX + 1.0f, scrollY + 1.0f),
                Vector2(CFG_SCROLL_W - 2.0f, SCROLL_H - 2.0f),
                MyColor(8, 10, 18, sc(255)), true);

            // Scrollbar thumb
            float thumbH = hasScroll
                ? std::max(24.0f, SCROLL_H * (kVisH / contentH))
                : SCROLL_H - 4.0f;
            float thumbY = hasScroll
                ? scrollY + 1.0f + (SCROLL_H - 2.0f - thumbH) * (scrollOff / maxS)
                : scrollY + 2.0f;

            const float tx = scrollX + 2.0f;
            const float tw = CFG_SCROLL_W - 4.0f;

            // Active = scrollbar was clicked/dragged within the last 600 ms
            const bool  scrollActive = (
            #if defined(PLATFORM_WINDOWS)
                GetTickCount64()
            #else
                static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count())
            #endif
            - lastScrollClick->load()) < 600;
            const bool  scrollFlash  = scrollActive && ((
            #if defined(PLATFORM_WINDOWS)
                GetTickCount64()
            #else
                static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count())
            #endif
            / 220) % 2 == 0);

            // Thumb drop shadow
            r->DrawRectangle(Vector2(tx + 1.0f, thumbY + 1.0f), Vector2(tw, thumbH),
                MyColor(0, 0, 0, sc(88)), true);

            // Thumb body — gold when scrollable, dark when at full size (no scroll needed)
            float thumbHalf = std::floor(thumbH * 0.5f);
            MyColor goldTop, goldBot;
            if (hasScroll) {
                if (scrollFlash) {
                    goldTop = MyColor(255, 235, 80,  sc(255));
                    goldBot = MyColor(215, 175, 28,  sc(255));
                } else if (scrollActive) {
                    goldTop = MyColor(235, 205, 50,  sc(250));
                    goldBot = MyColor(190, 148, 18,  sc(250));
                } else {
                    goldTop = MyColor(210, 178, 40,  sc(238));
                    goldBot = MyColor(165, 128, 12,  sc(238));
                }
            } else {
                goldTop = MyColor(42, 44, 60, sc(180));
                goldBot = MyColor(30, 32, 44, sc(180));
            }
            r->DrawRectangle(Vector2(tx, thumbY), Vector2(tw, thumbHalf), goldTop, true);
            r->DrawRectangle(Vector2(tx, thumbY + thumbHalf),
                Vector2(tw, thumbH - thumbHalf), goldBot, true);

            // Thumb raised bevel — gold highlight edges
            r->DrawRectangle(Vector2(tx, thumbY), Vector2(tw, 1.0f),
                MyColor(255, 245, 140, sc(hasScroll ? 210 : 100)), true);
            r->DrawRectangle(Vector2(tx, thumbY), Vector2(1.0f, thumbH),
                MyColor(245, 230, 110, sc(hasScroll ? 195 : 90)), true);
            r->DrawRectangle(Vector2(tx, thumbY + thumbH - 1.0f), Vector2(tw, 1.0f),
                MyColor(80, 55, 5, sc(hasScroll ? 210 : 100)), true);
            r->DrawRectangle(Vector2(tx + tw - 1.0f, thumbY), Vector2(1.0f, thumbH),
                MyColor(80, 55, 5, sc(hasScroll ? 210 : 100)), true);

            // Thumb grip lines (3 horizontal dashes centred in thumb)
            if (hasScroll && thumbH >= 18.0f) {
                float gCX = tx + tw * 0.5f;
                float gCY = thumbY + thumbH * 0.5f;
                for (int gi = -1; gi <= 1; ++gi) {
                    float gy = gCY + gi * 3.0f;
                    r->DrawRectangle(Vector2(gCX - 4.0f, gy - 1.0f),
                        Vector2(8.0f, 1.0f), MyColor(255, 245, 180, sc(55)), true);
                    r->DrawRectangle(Vector2(gCX - 4.0f, gy),
                        Vector2(8.0f, 1.0f), MyColor(0, 0, 0, sc(80)), true);
                }
            }
        };

        // Mouse-wheel: 18 px per notch, positive delta = scroll up
        configWindow->onMouseWheel = [setTabScroll](int delta) {
            setTabScroll(static_cast<float>(-delta) * 18.0f);
        };

        // Scrollbar track click: jump to proportional position.
        // Close-button clicks are handled by the "btn_circleclose" Button control.
        configWindow->onCustomMouseInput = [weakWin, actTab, tabScrollY, tabContentH,
                                             CFG_SCROLL_W, SCROLL_H, setTabScroll,
                                             lastScrollClick](float mx, float my) {
            auto w = weakWin.lock();
            if (!w) return;
            constexpr float kVisH = 370.0f;
            const float contY   = w->position.y + TITLEBAR_HEIGHT + 26.0f;
            const float scrollX = w->position.x + w->size.x - CFG_SCROLL_W - 7.0f;
            const float scrollY = contY + 5.0f;

            if (mx < scrollX || mx > scrollX + CFG_SCROLL_W) return;
            if (my < scrollY || my > scrollY + SCROLL_H)     return;

            // Mark scrollbar active so thumb flashes gold while dragging
            lastScrollClick->store(
            #if defined(PLATFORM_WINDOWS)
                GetTickCount64()
            #else
                static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count())
            #endif
            );

            int   t    = *actTab;
            float maxS = std::max(0.0f, (*tabContentH)[t] - kVisH);
            if (maxS <= 0.0f) return;
            float rel    = (my - scrollY) / SCROLL_H;
            float target = std::clamp(rel * maxS, 0.0f, maxS);
            float delta  = target - (*tabScrollY)[t];
            setTabScroll(delta);
        };
    }

    debug.logDebugMessage(LogLevel::LOG_INFO, L"CreateConfigWindow - Window created (%d controls)",
        (int)configWindow->controls.size());

    // Fade in from transparent — isVisible and m_fadeAlpha are set by ApplyWindowFadeCallback.
    ApplyWindowFade(GUIWindowFadeType::FadeIn, 0.35f, WIN_NAME);
}
