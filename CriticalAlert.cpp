// CriticalAlert.cpp -- see CriticalAlert.h.  Nothing here may call Debug: this is the end of the error path.
#include "Includes.h"
#include "CriticalAlert.h"

#include <chrono>
#include <cstdio>
#include <deque>
#include <mutex>
#include <set>
#include <thread>
#include <vector>

#if defined(PLATFORM_ANDROID)
    #include "AndroidApp.h"
    #include <android/log.h>
    #include <jni.h>
#elif defined(PLATFORM_LINUX)
    // X11 last: its macros (None, Bool, Status ...) must not leak into the project headers above.
    #include <X11/Xlib.h>
    #include <X11/Xutil.h>
    #include <X11/keysym.h>
    #include <sys/select.h>
#endif

std::atomic<bool> g_cpgeRenderHalt{ false };

#if defined(PLATFORM_APPLE)
void CpgeAppleShowAlert(const char* text, int warning);     // CriticalAlertApple.mm
#endif

namespace
{
    // A press already on its way from the game (fire button, held Enter) must not confirm the alert unseen.
    constexpr int kArmMs = 600;
    constexpr int kBlinkMs = 700;                   // the Amiga's flashing red border

#if defined(PLATFORM_WINDOWS)
    struct AlertState { std::wstring text; bool warning = false, lit = true, done = false; ULONGLONG shownAt = 0; };

    void AlertPaint(HWND wnd, AlertState& s)
    {
        PAINTSTRUCT ps; HDC screen = BeginPaint(wnd, &ps);
        RECT rc; GetClientRect(wnd, &rc);
        HDC dc = CreateCompatibleDC(screen);                                    // drawn off screen so the blink does not flicker
        HBITMAP bmp = CreateCompatibleBitmap(screen, rc.right, rc.bottom);
        HGDIOBJ oldBmp = SelectObject(dc, bmp);
        FillRect(dc, &rc, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));    // the cleared background

        const int fontH = (rc.bottom / 45 > 16) ? rc.bottom / 45 : 16;
        HFONT font = CreateFontW(-fontH, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                                 CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, FIXED_PITCH | FF_MODERN, L"Consolas");
        HGDIOBJ oldFont = SelectObject(dc, font);
        const int border = fontH / 3 + 2, margin = fontH / 2;
        RECT text = { margin + border + fontH, margin + border + fontH / 2, rc.right - margin - border - fontH, 0 };
        text.bottom = text.top;
        RECT measure = text;
        const UINT flags = DT_CENTER | DT_WORDBREAK | DT_NOPREFIX;
        DrawTextW(dc, s.text.c_str(), -1, &measure, flags | DT_CALCRECT);
        text.bottom = (measure.bottom < rc.bottom - margin - border) ? measure.bottom : rc.bottom - margin - border;

        RECT box = { margin, margin, rc.right - margin, text.bottom + fontH / 2 + border };
        const COLORREF ink = s.warning ? RGB(255, 210, 0) : RGB(255, 0, 0);
        if (s.lit)
        {
            HBRUSH edge = CreateSolidBrush(ink);
            FillRect(dc, &box, edge);
            DeleteObject(edge);
            RECT inner = box; InflateRect(&inner, -border, -border);
            FillRect(dc, &inner, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
        }
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, ink);
        DrawTextW(dc, s.text.c_str(), -1, &text, flags);

        BitBlt(screen, 0, 0, rc.right, rc.bottom, dc, 0, 0, SRCCOPY);
        SelectObject(dc, oldFont); SelectObject(dc, oldBmp);
        DeleteObject(font); DeleteObject(bmp); DeleteDC(dc);
        EndPaint(wnd, &ps);
    }

    LRESULT CALLBACK AlertProc(HWND wnd, UINT msg, WPARAM wp, LPARAM lp)
    {
        AlertState* s = reinterpret_cast<AlertState*>(GetWindowLongPtrW(wnd, GWLP_USERDATA));
        if (msg == WM_NCCREATE)
            SetWindowLongPtrW(wnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams));
        if (!s) return DefWindowProcW(wnd, msg, wp, lp);
        const bool armed = GetTickCount64() - s->shownAt >= static_cast<ULONGLONG>(kArmMs);
        switch (msg)
        {
        case WM_PAINT:       AlertPaint(wnd, *s); return 0;
        case WM_ERASEBKGND:  return 1;
        case WM_TIMER:       s->lit = !s->lit; InvalidateRect(wnd, nullptr, FALSE); return 0;
        case WM_LBUTTONDOWN: if (armed) s->done = true; return 0;
        case WM_KEYDOWN:     if (armed && !(lp & (1 << 30)) && (wp == VK_RETURN || wp == VK_ESCAPE || wp == VK_SPACE)) s->done = true; return 0;
        case WM_CLOSE:       s->done = true; return 0;
        default:             return DefWindowProcW(wnd, msg, wp, lp);
        }
    }

    void ShowAlert(const std::wstring& text, bool warning)
    {
        AlertState state; state.text = text; state.warning = warning;
        const HWND previous = GetForegroundWindow();
        int cursorShows = 0;
        const HINSTANCE inst = GetModuleHandleW(nullptr);
        WNDCLASSW wc = {};
        wc.lpfnWndProc = AlertProc; wc.hInstance = inst; wc.lpszClassName = L"CpgeGuruAlert";
        wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));            // IDC_ARROW
        RegisterClassW(&wc);

        // Cover the monitor the game is on, so only the alert is left on screen.
        MONITORINFO mi = {}; mi.cbSize = sizeof(mi);
        GetMonitorInfoW(MonitorFromWindow(previous, MONITOR_DEFAULTTOPRIMARY), &mi);
        const RECT& r = mi.rcMonitor;
        ClipCursor(nullptr); ReleaseCapture();                                  // the game may hold or hide the pointer
        while (cursorShows < 64) { ++cursorShows; if (ShowCursor(TRUE) >= 0) break; }
        state.shownAt = GetTickCount64();
        HWND wnd = CreateWindowExW(WS_EX_TOPMOST, wc.lpszClassName, L"CPGE Software Failure", WS_POPUP | WS_VISIBLE,
                                   r.left, r.top, r.right - r.left, r.bottom - r.top, nullptr, nullptr, inst, &state);
        if (!wnd)                                                               // last resort: the error must still be seen
        {
            MessageBoxW(nullptr, text.c_str(), L"CPGE Software Failure", MB_OK | MB_ICONERROR | MB_TOPMOST);
            return;
        }
        SetForegroundWindow(wnd); SetFocus(wnd);
        SetTimer(wnd, 1, kBlinkMs, nullptr);
        MSG msg;
        // Only this window's messages are pumped: the failed game window is not re-entered.
        while (!state.done && GetMessageW(&msg, wnd, 0, 0) > 0)
        {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        KillTimer(wnd, 1);
        DestroyWindow(wnd);
        if (warning)                                                            // the game carries on: give back focus and pointer state
        {
            for (int i = 0; i < cursorShows; ++i) ShowCursor(FALSE);
            if (previous) SetForegroundWindow(previous);
        }
    }

#else
    // The other window systems take plain ASCII here.
    std::string AlertNarrow(const std::wstring& w)
    {
        std::string out; out.reserve(w.size());
        for (wchar_t c : w) out += (c == L'\n' || (c >= 32 && c < 127)) ? static_cast<char>(c) : '?';
        return out;
    }

    #if defined(PLATFORM_ANDROID)
    // CpgeCriticalAlert.java draws the alert on the UI thread and returns once it is tapped.
    void ShowAlert(const std::wstring& wide, bool warning)
    {
        const std::string text = AlertNarrow(wide);
        __android_log_print(ANDROID_LOG_ERROR, "CPGE", "%s", text.c_str());
        struct android_app* app = AndroidApp::GetApp();
        if (!app || !app->activity || !app->activity->vm) return;
        JavaVM* vm = app->activity->vm;
        JNIEnv* env = nullptr;
        bool attached = false;
        if (vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) != JNI_OK)
        {
            if (vm->AttachCurrentThread(&env, nullptr) != JNI_OK) return;
            attached = true;
        }
        // The helper lives in the APK's classes.dex, so it is loaded through the activity's class loader.
        jobject activity = app->activity->clazz;
        jclass activityClass = env->GetObjectClass(activity);
        jmethodID getLoader = env->GetMethodID(activityClass, "getClassLoader", "()Ljava/lang/ClassLoader;");
        jobject loader = getLoader ? env->CallObjectMethod(activity, getLoader) : nullptr;
        if (loader && !env->ExceptionCheck())
        {
            jclass loaderClass = env->GetObjectClass(loader);
            jmethodID loadClass = env->GetMethodID(loaderClass, "loadClass", "(Ljava/lang/String;)Ljava/lang/Class;");
            jstring name = env->NewStringUTF("com.ultimanium.cpge.CpgeCriticalAlert");
            jclass helper = loadClass ? static_cast<jclass>(env->CallObjectMethod(loader, loadClass, name)) : nullptr;
            if (helper && !env->ExceptionCheck())
            {
                jmethodID show = env->GetStaticMethodID(helper, "show", "(Landroid/app/Activity;Ljava/lang/String;Z)V");
                if (show)
                {
                    jstring jtext = env->NewStringUTF(text.c_str());
                    env->CallStaticVoidMethod(helper, show, activity, jtext, static_cast<jboolean>(warning));
                }
            }
        }
        if (env->ExceptionCheck()) env->ExceptionClear();
        if (attached) vm->DetachCurrentThread();
    }

    #elif defined(PLATFORM_LINUX)
    void ShowAlert(const std::wstring& wide, bool warning)
    {
        const std::string text = AlertNarrow(wide);
        std::fprintf(stderr, "%s\n", text.c_str());                             // always on the terminal / in the journal as well
        Display* display = XOpenDisplay(nullptr);
        if (!display) return;
        const int screen = DefaultScreen(display);
        const int width = DisplayWidth(display, screen), height = DisplayHeight(display, screen);
        XSetWindowAttributes attr = {};
        attr.override_redirect = True;                                          // above everything, a fullscreen game included
        attr.background_pixel = BlackPixel(display, screen);                    // the cleared background
        attr.event_mask = ExposureMask | ButtonPressMask | KeyPressMask;
        const Window window = XCreateWindow(display, RootWindow(display, screen), 0, 0, width, height, 0, CopyFromParent, InputOutput,
                                            CopyFromParent, CWOverrideRedirect | CWBackPixel | CWEventMask, &attr);
        XMapRaised(display, window);
        XGrabKeyboard(display, window, True, GrabModeAsync, GrabModeAsync, CurrentTime);
        const GC gc = XCreateGC(display, window, 0, nullptr);
        XColor ink = {}; ink.red = 0xFFFF; ink.green = warning ? 0xD200 : 0; ink.flags = DoRed | DoGreen | DoBlue;
        XAllocColor(display, DefaultColormap(display, screen), &ink);
        XFontStruct* font = XLoadQueryFont(display, "10x20");
        if (!font) font = XLoadQueryFont(display, "fixed");
        if (font) XSetFont(display, gc, font->fid);
        const int charW = font ? font->max_bounds.width : 6, lineH = font ? font->ascent + font->descent + 4 : 16;

        // Word wrap by character count (the font is fixed pitch).
        const size_t perLine = static_cast<size_t>((width - 80) / charW > 20 ? (width - 80) / charW : 20);
        std::vector<std::string> lines;
        size_t start = 0;
        while (start <= text.size())
        {
            size_t end = text.find('\n', start);
            if (end == std::string::npos) end = text.size();
            std::string line = text.substr(start, end - start);
            while (line.size() > perLine)
            {
                size_t cut = line.rfind(' ', perLine);
                if (cut == std::string::npos || cut == 0) cut = perLine;
                lines.push_back(line.substr(0, cut));
                line.erase(0, (line[cut] == ' ') ? cut + 1 : cut);
            }
            lines.push_back(line);
            start = end + 1;
        }

        bool lit = true, done = false;
        const auto draw = [&]()
        {
            XClearWindow(display, window);
            XSetForeground(display, gc, ink.pixel);
            XSetLineAttributes(display, gc, 6, LineSolid, CapButt, JoinMiter);
            if (lit) XDrawRectangle(display, window, gc, 12, 12, width - 24, static_cast<int>(lines.size()) * lineH + 28);
            int y = 28 + (font ? font->ascent : 12);
            for (const std::string& l : lines)
            {
                const int length = static_cast<int>(l.size());
                XDrawString(display, window, gc, (width - length * charW) / 2, y, l.c_str(), length);
                y += lineH;
            }
            XFlush(display);
        };

        const auto shownAt = std::chrono::steady_clock::now();
        auto blinkAt = shownAt;
        const int fd = ConnectionNumber(display);
        while (!done)
        {
            while (XPending(display) > 0 && !done)
            {
                XEvent event;
                XNextEvent(display, &event);
                const bool armed = std::chrono::steady_clock::now() - shownAt >= std::chrono::milliseconds(kArmMs);
                if (event.type == Expose && event.xexpose.count == 0) draw();
                else if (event.type == ButtonPress) done = armed && event.xbutton.button == Button1;
                else if (event.type == KeyPress)
                {
                    const KeySym key = XLookupKeysym(&event.xkey, 0);
                    done = armed && (key == XK_Return || key == XK_KP_Enter || key == XK_Escape || key == XK_space);
                }
            }
            if (done) break;
            fd_set set; FD_ZERO(&set); FD_SET(fd, &set);
            timeval wait = { 0, 100000 };
            select(fd + 1, &set, nullptr, nullptr, &wait);
            if (std::chrono::steady_clock::now() - blinkAt >= std::chrono::milliseconds(kBlinkMs))
            {
                blinkAt = std::chrono::steady_clock::now();
                lit = !lit;
                draw();
            }
        }
        XUngrabKeyboard(display, CurrentTime);
        if (font) XFreeFont(display, font);
        XFreeGC(display, gc);
        XDestroyWindow(display, window);
        XCloseDisplay(display);
    }

    #elif defined(PLATFORM_APPLE)
    void ShowAlert(const std::wstring& wide, bool warning) { CpgeAppleShowAlert(AlertNarrow(wide).c_str(), warning ? 1 : 0); }

    #else
    void ShowAlert(const std::wstring& wide, bool) { std::fprintf(stderr, "%s\n", AlertNarrow(wide).c_str()); }
    #endif
#endif // PLATFORM_WINDOWS

    std::mutex g_warnMtx;                               // guards the two containers below
    std::deque<std::wstring> g_warnQueue;
    std::set<std::wstring> g_warnSeen;                  // each distinct warning is shown once; capped so changing text cannot grow it for ever
    std::atomic<bool> g_warnPending{ false }, g_warnLive{ false };

    void RaiseAlert(const wchar_t* kind, const std::wstring& details, unsigned level, bool warning)
    {
        static thread_local bool inside = false;        // an error raised while this thread is showing an alert is dropped, not stacked
        if (inside) return;
        static std::mutex oneAlert;                     // other failing threads wait here until the user has confirmed
        static bool fatalConfirmed = false;
        std::lock_guard<std::mutex> lock(oneAlert);
        if (fatalConfirmed) return;
        inside = true;

        g_cpgeRenderHalt.store(true);                   // pause the render system
        std::this_thread::sleep_for(std::chrono::milliseconds(60));     // let a frame already being drawn finish before the screen is covered

        // Amiga style code: the severity, then a hash of the details (FNV-1a) so the same failure always reads the same.
        unsigned hash = 2166136261u;
        for (wchar_t c : details) hash = (hash ^ static_cast<unsigned>(c)) * 16777619u;
        wchar_t code[40];
        std::swprintf(code, 40, L"#%08X.%08X", level, hash);

        std::wstring text = warning ? L"Recoverable Alert." : L"Software Failure.";
        text += L"     Press left mouse button to continue.\nGuru Meditation ";
        text += code;
        text += L"\n\n";
        text += kind;
        text += L"\n\n";
        text += (details.size() > 1200) ? details.substr(0, 1200) + L"..." : details;
        if (!warning) text += L"\n\nThe application will now shut down.";
        ShowAlert(text, warning);

        if (warning) g_cpgeRenderHalt.store(false);     // recoverable: drawing resumes
        else fatalConfirmed = true;
        inside = false;
    }
}

void CpgeShowCriticalAlert(const wchar_t* kind, const std::wstring& details, unsigned level)
{
    RaiseAlert(kind, details, level, false);
}

void CpgeQueueWarningAlert(const std::wstring& details)
{
    if (!g_warnLive.load()) return;
    std::lock_guard<std::mutex> lock(g_warnMtx);
    if (g_warnSeen.size() >= 256 || !g_warnSeen.insert(details).second) return;
    g_warnQueue.push_back(details);
    g_warnPending.store(true);
}

void CpgeShowPendingWarning()
{
    g_warnLive.store(true);
    if (!g_warnPending.load()) return;
    std::wstring details;
    {
        std::lock_guard<std::mutex> lock(g_warnMtx);
        if (!g_warnQueue.empty()) { details = g_warnQueue.front(); g_warnQueue.pop_front(); }
        g_warnPending.store(!g_warnQueue.empty());
    }
    if (!details.empty()) RaiseAlert(L"WARNING", details, 0, true);
}
