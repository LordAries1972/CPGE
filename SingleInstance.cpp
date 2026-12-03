// SingleInstance.cpp — see SingleInstance.h.
//
// Deliberately does NOT include Includes.h: the X11 headers define macros
// (None, KeyPress, ...) and a KeyCode type that collide with engine names, so
// this file stays self-contained.
#include "SingleInstance.h"

#if defined(_WIN32)
    #ifndef NOMINMAX
        #define NOMINMAX
    #endif
    #include <windows.h>
#elif defined(__ANDROID__)
    #include <android/log.h>
    #include <android_native_app_glue.h>
    #include <jni.h>
    #include <cstddef>
    #include <cstring>
    #include <cerrno>
    #include <sys/socket.h>
    #include <sys/un.h>
    #include <unistd.h>
#elif defined(__linux__)
    #include <cstddef>
    #include <cstdio>
    #include <cstring>
    #include <cerrno>
    #include <sys/socket.h>
    #include <sys/un.h>
    #include <unistd.h>
    #include <X11/Xlib.h>
    #include <X11/Xutil.h>
    #include <X11/keysym.h>
#endif

namespace
{
    const char* const kMessage = "CPGE Gaming System already Running!";

#if defined(_WIN32)
    HANDLE g_mutex = nullptr;
#elif defined(__linux__)    // also Android
    int g_socket = -1;
#endif
}

namespace CpgeSingleInstance
{
    bool Acquire()
    {
#if defined(_WIN32)
        if (g_mutex)
            return false;
        g_mutex = CreateMutexW(nullptr, FALSE, L"Global\\UltimaniumCPGE_GamingSystem_SingleInstance");
        const DWORD error = GetLastError();
        if (!g_mutex)
            return error != ERROR_ACCESS_DENIED;        // denied = another user's instance owns it
        if (error == ERROR_ALREADY_EXISTS)
        {
            CloseHandle(g_mutex);
            g_mutex = nullptr;
            return false;
        }
        return true;
#elif defined(__linux__)
        if (g_socket >= 0)
            return false;
        // CLOEXEC: a relaunched executable must not inherit the lock.
        const int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
        if (fd < 0)
            return true;
        sockaddr_un address;
        std::memset(&address, 0, sizeof(address));
        address.sun_family = AF_UNIX;
        // A leading NUL selects the abstract namespace: no file system entry.
        static const char kName[] = "ultimanium-cpge-gaming-system";
        std::memcpy(address.sun_path + 1, kName, sizeof(kName) - 1);
        const socklen_t length = static_cast<socklen_t>(offsetof(sockaddr_un, sun_path) + sizeof(kName));
        if (bind(fd, reinterpret_cast<const sockaddr*>(&address), length) != 0)
        {
            const bool inUse = (errno == EADDRINUSE);
            close(fd);
            return !inUse;
        }
        g_socket = fd;
        return true;
#else
        return true;        // macOS / iOS: not implemented
#endif
    }

    void Release()
    {
#if defined(_WIN32)
        if (g_mutex)
        {
            CloseHandle(g_mutex);
            g_mutex = nullptr;
        }
#elif defined(__linux__)
        if (g_socket >= 0)
        {
            close(g_socket);
            g_socket = -1;
        }
#endif
    }

    void ShowAlreadyRunning(void* androidApp)
    {
#if defined(_WIN32)
        (void)androidApp;
        MessageBoxA(nullptr, kMessage, "CPGE Gaming System", MB_OK | MB_ICONWARNING | MB_SETFOREGROUND | MB_TOPMOST);
#elif defined(__ANDROID__)
        __android_log_print(ANDROID_LOG_WARN, "CPGE", "%s", kMessage);
        android_app* app = static_cast<android_app*>(androidApp);
        if (!app || !app->activity)
            return;

        bool shown = false;
        JavaVM* vm = app->activity->vm;
        JNIEnv* env = nullptr;
        if (vm && vm->AttachCurrentThread(&env, nullptr) == JNI_OK && env)
        {
            // The helper class lives in the APK's classes.dex, so it is loaded
            // through the activity's class loader (FindClass on a native
            // thread only sees system classes).
            jobject activity = app->activity->clazz;
            jclass activityClass = env->GetObjectClass(activity);
            jmethodID getLoader = env->GetMethodID(activityClass, "getClassLoader", "()Ljava/lang/ClassLoader;");
            jobject loader = getLoader ? env->CallObjectMethod(activity, getLoader) : nullptr;
            if (loader && !env->ExceptionCheck())
            {
                jclass loaderClass = env->GetObjectClass(loader);
                jmethodID loadClass = env->GetMethodID(loaderClass, "loadClass", "(Ljava/lang/String;)Ljava/lang/Class;");
                jstring name = env->NewStringUTF("com.ultimanium.cpge.CpgeSingleInstance");
                jclass helper = loadClass ? static_cast<jclass>(env->CallObjectMethod(loader, loadClass, name)) : nullptr;
                if (helper && !env->ExceptionCheck())
                {
                    jmethodID show = env->GetStaticMethodID(helper, "show", "(Landroid/app/Activity;Ljava/lang/String;)V");
                    if (show)
                    {
                        jstring text = env->NewStringUTF(kMessage);
                        env->CallStaticVoidMethod(helper, show, activity, text);
                        shown = !env->ExceptionCheck();
                    }
                }
            }
            if (env->ExceptionCheck())
                env->ExceptionClear();
            vm->DetachCurrentThread();      // also frees the local references
        }
        if (!shown)
            ANativeActivity_finish(app->activity);
#elif defined(__linux__)
        (void)androidApp;
        // Always on the terminal / in the journal as well.
        std::fprintf(stderr, "%s\n", kMessage);

        // A small self-drawn X11 dialog: no toolkit or helper program needed.
        Display* display = XOpenDisplay(nullptr);
        if (!display)
            return;
        const int screen = DefaultScreen(display);
        const int width = 420, height = 140;
        const int x = (DisplayWidth(display, screen) - width) / 2;
        const int y = (DisplayHeight(display, screen) - height) / 2;
        const Window window = XCreateSimpleWindow(display, RootWindow(display, screen), x, y, width, height, 1,
                                                  BlackPixel(display, screen), WhitePixel(display, screen));
        XStoreName(display, window, "CPGE Gaming System");
        XSizeHints hints;
        std::memset(&hints, 0, sizeof(hints));
        hints.flags = PPosition | PMinSize | PMaxSize;
        hints.x = x;
        hints.y = y;
        hints.min_width = hints.max_width = width;
        hints.min_height = hints.max_height = height;
        XSetWMNormalHints(display, window, &hints);
        Atom closeAtom = XInternAtom(display, "WM_DELETE_WINDOW", False);
        XSetWMProtocols(display, window, &closeAtom, 1);
        XSelectInput(display, window, ExposureMask | ButtonReleaseMask | KeyPressMask);
        XMapRaised(display, window);

        const GC gc = DefaultGC(display, screen);
        XFontStruct* font = XQueryFont(display, XGContextFromGC(gc));
        const int buttonW = 90, buttonH = 30, buttonX = (width - buttonW) / 2, buttonY = height - buttonH - 20;
        const auto centred = [&](const char* text, int centreX, int baseline)
        {
            const int length = static_cast<int>(std::strlen(text));
            const int textW = font ? XTextWidth(font, text, length) : length * 6;
            XDrawString(display, window, gc, centreX - textW / 2, baseline, text, length);
        };

        bool open = true;
        while (open)
        {
            XEvent event;
            XNextEvent(display, &event);
            if (event.type == Expose && event.xexpose.count == 0)
            {
                centred(kMessage, width / 2, 55);
                XDrawRectangle(display, window, gc, buttonX, buttonY, buttonW, buttonH);
                centred("OK", width / 2, buttonY + 20);
            }
            else if (event.type == ButtonRelease)
            {
                const XButtonEvent& b = event.xbutton;
                if (b.x >= buttonX && b.x <= buttonX + buttonW && b.y >= buttonY && b.y <= buttonY + buttonH)
                    open = false;
            }
            else if (event.type == KeyPress)
            {
                const KeySym key = XLookupKeysym(&event.xkey, 0);
                if (key == XK_Return || key == XK_KP_Enter || key == XK_Escape || key == XK_space)
                    open = false;
            }
            else if (event.type == ClientMessage && static_cast<Atom>(event.xclient.data.l[0]) == closeAtom)
            {
                open = false;
            }
        }
        if (font)
            XFreeFontInfo(nullptr, font, 1);
        XDestroyWindow(display, window);
        XCloseDisplay(display);
#else
        (void)androidApp;
#endif
    }
}
