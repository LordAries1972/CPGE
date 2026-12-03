#pragma once

#if defined(PLATFORM_WINDOWS)
    // All backends use client pixels for rendering. Account for the fixed border
    // at the window's DPI, and fit large configured modes inside this monitor's
    // work area (including secondary monitors with negative desktop coordinates).
    inline bool PlaceBorderedGameWindow(HWND window, int& width, int& height)
    {
        if (!window || width <= 0 || height <= 0) return false;
        MONITORINFO monitor = { sizeof(monitor) };
        if (!GetMonitorInfo(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &monitor)) return false;
        const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
        const DWORD exStyle = static_cast<DWORD>(GetWindowLongPtr(window, GWL_EXSTYLE)) & ~WS_EX_TOPMOST;
        RECT frame = { 0, 0, 0, 0 };
        using AdjustForDpi = BOOL(WINAPI*)(LPRECT, DWORD, BOOL, DWORD, UINT);
        const auto adjust = reinterpret_cast<AdjustForDpi>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "AdjustWindowRectExForDpi"));
        const BOOL adjusted = adjust ? adjust(&frame, style, FALSE, exStyle, GetDpiForWindow(window))
            : AdjustWindowRectEx(&frame, style, FALSE, exStyle);
        if (!adjusted) return false;
        const int borderW = frame.right - frame.left, borderH = frame.bottom - frame.top;
        const int availableW = monitor.rcWork.right - monitor.rcWork.left - borderW;
        const int availableH = monitor.rcWork.bottom - monitor.rcWork.top - borderH;
        if (availableW <= 0 || availableH <= 0) return false;
        const double scaleW = static_cast<double>(availableW) / width, scaleH = static_cast<double>(availableH) / height;
        const double scale = scaleW < scaleH ? scaleW : scaleH;
        if (scale < 1.0) { width = static_cast<int>(width * scale); height = static_cast<int>(height * scale); }
        if (width < 1 || height < 1) return false;
        SetWindowLongPtr(window, GWL_STYLE, style);
        SetWindowLongPtr(window, GWL_EXSTYLE, exStyle);
        const int outerW = width + borderW, outerH = height + borderH;
        if (!SetWindowPos(window, HWND_NOTOPMOST,
            monitor.rcWork.left + (monitor.rcWork.right - monitor.rcWork.left - outerW) / 2,
            monitor.rcWork.top + (monitor.rcWork.bottom - monitor.rcWork.top - outerH) / 2,
            outerW, outerH, SWP_FRAMECHANGED | SWP_SHOWWINDOW)) return false;
        RECT client = {};
        if (!GetClientRect(window, &client)) return false;
        width = client.right - client.left; height = client.bottom - client.top;
        return width > 0 && height > 0;
    }
#endif

#include "Platform.h"   // HWND / RECT / UINT / LPCWSTR portable aliases (non-Windows)
#include <cstring>      // std::memset (Linux WindowMetrics constructor)
#include <chrono>
#include <tuple>
#include <string>

#if defined(PLATFORM_WINDOWS)

enum WindowsVersion
{
    WINVER_UNKNOWN = 0,								        // Unsupported Version
	WINVER_WIN7 = 1,								        // Windows Version 7    (DirectX11.0 Minimum with SP1 installed to get 11.1)
	WINVER_WIN8 = 2,								        // Windows Version 8
	WINVER_WIN8_1 = 3,								        // Windows Version 8.1  (DirectX11.1) supported.
	WINVER_WIN10 = 4,								        // Windows Version 10   (DirectX11.1/12 Minimum Requirement)
	WINVER_WIN11 = 5,								        // Windows Version 11.  (DirectX12)
};

// Structure to hold comprehensive window metrics information
struct WindowMetrics {
    // Window handle
    HWND hWnd;
    bool isFullScreen;
    bool isBorderless;

    // Window position and size (screen coordinates)
    int x;
    int y;
    int width;
    int height;

    // Client area size (client coordinates)
    int clientWidth;
    int clientHeight;

    // Borders and non-client areas (calculated)
    int borderWidth;
    int titleBarHeight;

    // DPI information
    UINT dpi;
    float dpiScaleFactor;

    // System metrics (from GetSystemMetricsForDpi)
    int systemBorderWidth;
    int systemBorderHeight;
    int systemTitleBarHeight;
    int menuBarHeight;

    // Window state
    bool isMaximized;
    bool isMinimized;
    bool hasToolWindowBorder;
    bool hasDialogFrame;

    // Monitor information
    RECT monitorWorkArea;
    RECT monitorFullArea;
    bool isPrimaryMonitor;

    // Constructor - initialize with default values
    WindowMetrics() :
        hWnd(NULL), isFullScreen(false), isBorderless(false),
        x(0), y(0), width(0), height(0),
        clientWidth(0), clientHeight(0),
        borderWidth(0), titleBarHeight(0),
        dpi(96), dpiScaleFactor(1.0f),
        systemBorderWidth(0), systemBorderHeight(0),
        systemTitleBarHeight(0), menuBarHeight(0),
        isMaximized(false), isMinimized(false),
        hasToolWindowBorder(false), hasDialogFrame(false),
        isPrimaryMonitor(false)
    {
        ZeroMemory(&monitorWorkArea, sizeof(RECT));
        ZeroMemory(&monitorFullArea, sizeof(RECT));
    }
}; 

class SystemUtils
{
public:
	SystemUtils();
	~SystemUtils();

	WindowsVersion GetWindowsVersion();
	void CenterSystemWindow(HWND hwnd);
	void DisableMouseCursor();
	void EnableMouseCursor();
	RECT GetSystemWindowSize(HWND hWnd);
	void DestroySystemWindow(HINSTANCE hInstance, HWND hwnd, LPCWSTR classname);
	void GetMessageAndProcess();
	void ProcessMessages();
	bool IsWindowMinimized();
    bool GetWindowMetrics(HWND hWnd, WindowMetrics& outMetrics);
    bool Is64BitOperatingSystem();
    std::wstring GetProcessorArchitecture();
    void StartTimer();                                                   // Resets timer to current time
    bool CheckElapsedTime(int NumOfSeconds);                             // Checks if specified seconds have elapsed since StartTimer()

    std::tuple<int, int> GetPrimaryMonitorFullScreenSize();
	std::wstring Get_Current_Directory();
	std::wstring ToWString(const std::string& input);
	std::wstring widen(const std::string& str);
	std::wstring StripQuotes(const std::wstring& input);
	std::wstring GetExecutableVersion();
	std::tuple<int, int> ScaleMouseCoordinates(int originalX, int originalY, int originalWidth, int originalHeight, int newWidth, int newHeight);

private:
    // Timer functionality for elapsed time checking
    std::chrono::high_resolution_clock::time_point m_timerStartTime;     // Stores the start time for timer operations
    bool m_timerInitialized;                                             // Flag to track if timer has been started

};

#else
// ----------------------------------------------------------------------------------------------
// Linux / Android / Apple branch — portable window-system interface.
//
// WinSystem.h is included by 8 Linux-built files (Configuration, Models, both
// cameras, GUIConfigWindow, GUIWindows, both renderers), but the Windows
// implementation (WinSystem.cpp) is not in the Linux build. This branch keeps
// the exact same WindowMetrics / SystemUtils interface so those files compile
// unchanged; the methods are implemented in WinSystemLinux.cpp (X11 where a
// real answer exists, std::filesystem/chrono elsewhere, silent no-op where
// the concept does not exist on Linux, e.g. the Win32 message pump) and in
// WinSystemAndroid.cpp for Android (ANativeWindow / internal storage).
//
// HWND here is the portable void* alias from Platform.h: on Linux it carries
// an X11 Window cast through uintptr_t; on Android it carries an
// ANativeWindow*; hInstance is unused (always null).
// ----------------------------------------------------------------------------------------------
enum WindowsVersion
{
    WINVER_UNKNOWN = 0,                                    // Unsupported Version
    WINVER_WIN7 = 1,                                       // Windows Version 7
    WINVER_WIN8 = 2,                                       // Windows Version 8
    WINVER_WIN8_1 = 3,                                     // Windows Version 8.1
    WINVER_WIN10 = 4,                                      // Windows Version 10
    WINVER_WIN11 = 5,                                      // Windows Version 11
};

// Structure to hold comprehensive window metrics information
struct WindowMetrics {
    // Window handle (Linux: X11 Window carried as void*)
    HWND hWnd;
    bool isFullScreen;
    bool isBorderless;

    // Window position and size (screen coordinates)
    int x;
    int y;
    int width;
    int height;

    // Client area size (client coordinates)
    int clientWidth;
    int clientHeight;

    // Borders and non-client areas (calculated)
    int borderWidth;
    int titleBarHeight;

    // DPI information
    UINT dpi;
    float dpiScaleFactor;

    // System metrics
    int systemBorderWidth;
    int systemBorderHeight;
    int systemTitleBarHeight;
    int menuBarHeight;

    // Window state
    bool isMaximized;
    bool isMinimized;
    bool hasToolWindowBorder;
    bool hasDialogFrame;

    // Monitor information
    RECT monitorWorkArea;
    RECT monitorFullArea;
    bool isPrimaryMonitor;

    // Constructor - initialize with default values
    WindowMetrics() :
        hWnd(nullptr), isFullScreen(false), isBorderless(false),
        x(0), y(0), width(0), height(0),
        clientWidth(0), clientHeight(0),
        borderWidth(0), titleBarHeight(0),
        dpi(96), dpiScaleFactor(1.0f),
        systemBorderWidth(0), systemBorderHeight(0),
        systemTitleBarHeight(0), menuBarHeight(0),
        isMaximized(false), isMinimized(false),
        hasToolWindowBorder(false), hasDialogFrame(false),
        isPrimaryMonitor(false)
    {
        std::memset(&monitorWorkArea, 0, sizeof(RECT));
        std::memset(&monitorFullArea, 0, sizeof(RECT));
    }
};

class SystemUtils
{
public:
    SystemUtils();
    ~SystemUtils();

    WindowsVersion GetWindowsVersion();
    void CenterSystemWindow(HWND hwnd);
    void DisableMouseCursor();
    void EnableMouseCursor();
    RECT GetSystemWindowSize(HWND hWnd);
    void DestroySystemWindow(HINSTANCE hInstance, HWND hwnd, LPCWSTR classname);
    void GetMessageAndProcess();
    void ProcessMessages();
    bool IsWindowMinimized();
    bool GetWindowMetrics(HWND hWnd, WindowMetrics& outMetrics);
    bool Is64BitOperatingSystem();
    std::wstring GetProcessorArchitecture();
    void StartTimer();                                                   // Resets timer to current time
    bool CheckElapsedTime(int NumOfSeconds);                             // Checks if specified seconds have elapsed since StartTimer()

    std::tuple<int, int> GetPrimaryMonitorFullScreenSize();
    std::wstring Get_Current_Directory();
    std::wstring ToWString(const std::string& input);
    std::wstring widen(const std::string& str);
    std::wstring StripQuotes(const std::wstring& input);
    std::wstring GetExecutableVersion();
    std::tuple<int, int> ScaleMouseCoordinates(int originalX, int originalY, int originalWidth, int originalHeight, int newWidth, int newHeight);

private:
    // Timer functionality for elapsed time checking
    std::chrono::high_resolution_clock::time_point m_timerStartTime;     // Stores the start time for timer operations
    bool m_timerInitialized;                                             // Flag to track if timer has been started

};
#endif // PLATFORM_WINDOWS
