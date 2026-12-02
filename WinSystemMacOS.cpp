// ----------------------------------------------------------------------------------------------
// WinSystemMacOS.cpp -- macOS implementation of the SystemUtils interface (see WinSystem.h).
//
// This file is compiled ONLY by the macOS build (Metal/CMakeLists.txt); the Windows
// implementation lives in WinSystem.cpp, the Linux one in WinSystemLinux.cpp and the Android
// one in WinSystemAndroid.cpp, all untouched. It mirrors the Windows method set one-for-one so
// shared code (Configuration, Models, SceneManager, IOLoaderThread, the renderers, main.cpp)
// compiles unchanged:
//
//   * Pure string/timer math (ToWString, widen, StripQuotes, ScaleMouseCoordinates,
//     StartTimer, CheckElapsedTime) is the same logic as WinSystemAndroid.cpp.
//   * Filesystem queries use the app-support directory (the only writable directory an
//     app owns): on macOS getcwd() is the user's home or the bundle directory and is not
//     a safe place for saves, so Get_Current_Directory() returns
//     AppleApp::GetWritableDataPath().
//   * Window queries use the CAMetalLayer directly (the HWND carried by callers is a
//     CAMetalLayer* — see Platform.h and main.cpp's AppleApp_RunEngine). The layer's
//     drawableSize is read through metal-cpp (pure C++), so this file stays a .cpp:
//     NO AppKit call appears here — everything that needs AppKit lives behind
//     AppleApp.h helpers implemented in AppleApp.mm (IsWindowMinimized,
//     CenterWindow), and cursor hiding uses the CoreGraphics C API
//     (CGDisplayHideCursor / CGDisplayShowCursor).
//   * Concepts with no macOS equivalent (Win32 message pump, window class destruction,
//     Windows version) are silent no-ops or return a safe default; the main loop pumps
//     nothing itself (PumpPlatformMessages in main.cpp is a no-op — NSApplication owns
//     the event loop).
// ----------------------------------------------------------------------------------------------
#include "Includes.h"
#include "WinSystem.h"
#include "Debug.h"
#include "AppleApp.h"
#include "Configuration.h"          // config (fallback window size)

#include <cstdlib>          // std::mbstowcs
#include <cwchar>           // std::mbstowcs
#include <sys/utsname.h>    // uname()

#include <QuartzCore/QuartzCore.hpp>    // CA::MetalLayer::drawableSize()
#include <CoreGraphics/CGDisplay.h>     // CGDisplayHideCursor/ShowCursor, CGDisplayBounds
#include <CoreGraphics/CGDirectDisplay.h>

namespace
{
// Narrow (UTF-8/ASCII) -> wide conversion shared by ToWString/widen.
// mbstowcs honours the current C locale; log/config strings are ASCII in
// practice, so the byte-wise fallback is exact for them and never fails.
std::wstring WidenString(const std::string& input)
{
    if (input.empty())
        return L"";
    std::wstring result(input.size(), L'\0');
    std::size_t converted = std::mbstowcs(result.data(), input.c_str(), input.size());
    if (converted == static_cast<std::size_t>(-1))
        result.assign(input.begin(), input.end());   // invalid multibyte: widen byte-wise
    else
        result.resize(converted);
    return result;
}

// The CAMetalLayer hidden inside an HWND (see Platform.h). Returns nullptr for null.
CA::MetalLayer* MetalLayerFromHandle(HWND hWnd)
{
    if (!hWnd)
        return nullptr;
    return reinterpret_cast<CA::MetalLayer*>(hWnd);
}

// Window size in pixels from the layer's drawableSize (set by the Metal
// renderer at Initialize, updated on resize). Falls back to the configured
// resolution so callers never divide by zero or create a 0x0 window when
// the renderer has not configured the layer yet.
void WindowSizePixels(HWND hWnd, int& outWidth, int& outHeight)
{
    outWidth = 0;
    outHeight = 0;
    CA::MetalLayer* layer = MetalLayerFromHandle(hWnd);
    if (layer)
    {
        const CGSize size = layer->drawableSize();
        if (size.width > 0 && size.height > 0)
        {
            outWidth = static_cast<int>(size.width);
            outHeight = static_cast<int>(size.height);
            return;
        }
    }
    // No layer yet (or no drawable size): the configured resolution is
    // what the window was created at (AppleApp.mm reads the same values).
    outWidth = config.myConfig.resolutionWidth;
    outHeight = config.myConfig.resolutionHeight;
    if (outWidth <= 0) outWidth = 800;
    if (outHeight <= 0) outHeight = 600;
}
} // namespace

SystemUtils::SystemUtils() : m_timerInitialized(false)
{
    m_timerStartTime = std::chrono::high_resolution_clock::time_point{};
}

SystemUtils::~SystemUtils() {}

WindowsVersion SystemUtils::GetWindowsVersion()
{
    // There is no Windows version on macOS; callers only use this behind
    // PLATFORM_WINDOWS guards, but return the safe "unknown" value anyway.
    return WINVER_UNKNOWN;
}

void SystemUtils::CenterSystemWindow(HWND /*hwnd*/)
{
    // The NSWindow is owned by AppleApp.mm; centre it through there.
    AppleApp::CenterWindow();
}

void SystemUtils::DisableMouseCursor()
{
    // CGDisplayHideCursor is display-wide and reference-counted like the
    // Win32 ShowCursor counter: every hide needs exactly one show, and
    // the engine already pairs Disable/EnableMouseCursor that way.
    CGDisplayHideCursor(kCGDirectMainDisplay);
}

void SystemUtils::EnableMouseCursor()
{
    CGDisplayShowCursor(kCGDirectMainDisplay);
}

RECT SystemUtils::GetSystemWindowSize(HWND hWnd)
{
    RECT rect{ 0, 0, 0, 0 };
    int width = 0, height = 0;
    WindowSizePixels(hWnd, width, height);
    rect.right = width;
    rect.bottom = height;
    return rect;
}

void SystemUtils::DestroySystemWindow(HINSTANCE /*hInstance*/, HWND /*hwnd*/, LPCWSTR /*classname*/)
{
    // No-op on macOS: the NSWindow is owned by AppleApp.mm and is
    // destroyed by the app at termination, not by the engine.
}

void SystemUtils::GetMessageAndProcess()
{
    // No-op on macOS: there is no Win32 message queue. NSApplication owns
    // the event loop (PumpPlatformMessages in main.cpp is a no-op).
}

void SystemUtils::ProcessMessages()
{
    // No-op on macOS (see GetMessageAndProcess).
}

bool SystemUtils::IsWindowMinimized()
{
    return AppleApp::IsWindowMinimized();
}

bool SystemUtils::GetWindowMetrics(HWND hWnd, WindowMetrics& outMetrics)
{
    int width = 0, height = 0;
    WindowSizePixels(hWnd, width, height);
    if (width <= 0 || height <= 0)
    {
        debug.logDebugMessage(LogLevel::LOG_ERROR, L"GetWindowMetrics: window has no size yet");
        return false;
    }

    // macOS logical DPI is 96 at scale 1.0; a Retina display (scale 2.0)
    // reports 192. dpiScaleFactor is what the GUI layout uses.
    const float scale = AppleApp::GetContentScale();
    const UINT dpi = static_cast<UINT>(96.0f * (scale > 0.0f ? scale : 1.0f));
    outMetrics.hWnd         = hWnd;
    outMetrics.x            = 0;
    outMetrics.y            = 0;
    outMetrics.width        = width;
    outMetrics.height       = height;
    outMetrics.clientWidth  = width;
    outMetrics.clientHeight = height;
    outMetrics.borderWidth  = 0;
    outMetrics.titleBarHeight = 0;
    outMetrics.dpi          = dpi;
    outMetrics.dpiScaleFactor = scale > 0.0f ? scale : 1.0f;
    outMetrics.systemBorderWidth  = 0;
    outMetrics.systemBorderHeight = 0;
    outMetrics.systemTitleBarHeight = 0;
    outMetrics.menuBarHeight = 0;
    outMetrics.isMaximized  = false;
    outMetrics.isMinimized  = IsWindowMinimized();
    outMetrics.hasToolWindowBorder = false;
    outMetrics.hasDialogFrame = false;
    outMetrics.monitorWorkArea = { 0, 0, width, height };
    outMetrics.monitorFullArea = outMetrics.monitorWorkArea;
    outMetrics.isPrimaryMonitor = true;
    outMetrics.isFullScreen = false;
    outMetrics.isBorderless = false;

    return true;
}

bool SystemUtils::Is64BitOperatingSystem()
{
    return sizeof(void*) == 8;
}

std::wstring SystemUtils::GetProcessorArchitecture()
{
    // uname() machine field: "arm64" (Apple Silicon), "x86_64" (Intel).
    struct utsname info {};
    if (uname(&info) == 0)
        return WidenString(info.machine);
    return L"Unknown";
}

void SystemUtils::StartTimer()
{
    // Capture the current high-resolution time point (same semantics as the
    // Windows version: high_resolution_clock for maximum precision).
    m_timerStartTime = std::chrono::high_resolution_clock::now();
    m_timerInitialized = true;
}

bool SystemUtils::CheckElapsedTime(int NumOfSeconds)
{
    // Validate that the timer has been initialized with StartTimer()
    if (!m_timerInitialized)
    {
        debug.logDebugMessage(LogLevel::LOG_ERROR, L"CheckElapsedTime() called before StartTimer() - timer not initialized");
        return false;
    }

    // Validate input parameter - negative seconds don't make sense
    if (NumOfSeconds < 0)
    {
        debug.logDebugMessage(LogLevel::LOG_WARNING, L"CheckElapsedTime() called with negative seconds (%d) - returning false", NumOfSeconds);
        return false;
    }

    // Capture current time for elapsed time calculation
    auto currentTime = std::chrono::high_resolution_clock::now();
    auto elapsedDuration = currentTime - m_timerStartTime;
    auto elapsedSeconds = std::chrono::duration_cast<std::chrono::seconds>(elapsedDuration).count();

    return elapsedSeconds >= NumOfSeconds;
}

std::tuple<int, int> SystemUtils::GetPrimaryMonitorFullScreenSize()
{
    // The main display's bounds in pixels (CoreGraphics C API — no AppKit).
    // Falls back to a common size so callers never divide by zero when no
    // display is available (headless test host).
    const CGRect bounds = CGDisplayBounds(CGMainDisplayID());
    const int width = static_cast<int>(bounds.size.width);
    const int height = static_cast<int>(bounds.size.height);
    if (width > 0 && height > 0)
        return std::make_tuple(width, height);

    debug.logDebugMessage(LogLevel::LOG_WARNING, L"GetPrimaryMonitorFullScreenSize: no main display, defaulting to 1920x1080");
    return std::make_tuple(1920, 1080);
}

std::wstring SystemUtils::Get_Current_Directory()
{
    // The writable home of the app is its Application Support directory,
    // so that is the engine's base directory: GameConfig.cfg, DebugLog.txt
    // and saves all live there (mirrors Android's internalDataPath).
    return WidenString(AppleApp::GetWritableDataPath());
}

std::wstring SystemUtils::ToWString(const std::string& input)
{
    return WidenString(input);
}

std::wstring SystemUtils::widen(const std::string& str)
{
    return WidenString(str);
}

std::wstring SystemUtils::StripQuotes(const std::wstring& input)
{
    std::wstring trimmed = input;
    // Remove leading/trailing whitespace
    trimmed.erase(0, trimmed.find_first_not_of(L" \t\r\n"));
    trimmed.erase(trimmed.find_last_not_of(L" \t\r\n") + 1);

    if (trimmed.size() >= 2 && trimmed.front() == L'"' && trimmed.back() == L'"')
        return trimmed.substr(1, trimmed.size() - 2);

    return trimmed;
}

std::wstring SystemUtils::GetExecutableVersion()
{
    // macOS has no Win32 version resource; the engine's build identity lives
    // in Version.id / BuildInfo.h instead.
    return L"";
}

std::tuple<int, int> SystemUtils::ScaleMouseCoordinates(int originalX, int originalY, int originalWidth, int originalHeight, int newWidth, int newHeight)
{
    if (originalWidth == 0 || originalHeight == 0)
    {
        debug.logLevelMessage(LogLevel::LOG_WARNING, L"Original width or height is zero.");
        return std::make_tuple(0, 0);
    }

    // Calculate scaling ratios
    float scaleX = static_cast<float>(newWidth) / originalWidth;
    float scaleY = static_cast<float>(newHeight) / originalHeight;

    // Scale the mouse coordinates
    int scaledX = static_cast<int>(originalX * scaleX);
    int scaledY = static_cast<int>(originalY * scaleY);

    // Apply clamping if required.
    scaledX = std::min(std::max(scaledX, 0), newWidth - 1);
    scaledY = std::min(std::max(scaledY, 0), newHeight - 1);

    // Return the scaled coordinates
    return std::make_tuple(scaledX, scaledY);
}
