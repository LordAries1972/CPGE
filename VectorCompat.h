// VectorCompat.h
//
// The small set of Win32 / MSVC names the vector games use, implemented for Linux and Android.
// Include it AFTER every standard and engine header (it redefines swprintf).  On Windows the
// whole file is empty, so the Windows build is not affected.
#pragma once

#include "Platform.h"

#if !defined(PLATFORM_WINDOWS)

#include "KeyboardHandler.h"
#include "VectorPlatform.h"
#include <cerrno>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <cwchar>
#include <cwctype>
#include <string>

// ---------------------------------------------------------------- virtual-key codes (Windows values)
constexpr int VK_LBUTTON = 0x01, VK_RBUTTON = 0x02, VK_MBUTTON = 0x04, VK_BACK = 0x08, VK_TAB = 0x09, VK_RETURN = 0x0D;
constexpr int VK_SHIFT = 0x10, VK_CONTROL = 0x11, VK_MENU = 0x12, VK_PAUSE = 0x13, VK_CAPITAL = 0x14, VK_ESCAPE = 0x1B;
constexpr int VK_SPACE = 0x20, VK_PRIOR = 0x21, VK_NEXT = 0x22, VK_END = 0x23, VK_HOME = 0x24;
constexpr int VK_LEFT = 0x25, VK_UP = 0x26, VK_RIGHT = 0x27, VK_DOWN = 0x28, VK_INSERT = 0x2D, VK_DELETE = 0x2E;
constexpr int VK_NUMPAD0 = 0x60, VK_MULTIPLY = 0x6A, VK_ADD = 0x6B, VK_SUBTRACT = 0x6D, VK_DECIMAL = 0x6E, VK_DIVIDE = 0x6F;
constexpr int VK_F1 = 0x70, VK_F2 = 0x71, VK_F3 = 0x72, VK_F4 = 0x73, VK_F5 = 0x74, VK_F6 = 0x75;
constexpr int VK_F7 = 0x76, VK_F8 = 0x77, VK_F9 = 0x78, VK_F10 = 0x79, VK_F11 = 0x7A, VK_F12 = 0x7B;
constexpr int VK_LSHIFT = 0xA0, VK_RSHIFT = 0xA1, VK_LCONTROL = 0xA2, VK_RCONTROL = 0xA3, VK_LMENU = 0xA4, VK_RMENU = 0xA5;
constexpr int VK_OEM_1 = 0xBA, VK_OEM_PLUS = 0xBB, VK_OEM_COMMA = 0xBC, VK_OEM_MINUS = 0xBD, VK_OEM_PERIOD = 0xBE;
constexpr int VK_OEM_2 = 0xBF, VK_OEM_3 = 0xC0, VK_OEM_4 = 0xDB, VK_OEM_5 = 0xDC, VK_OEM_6 = 0xDD, VK_OEM_7 = 0xDE;

// A Windows virtual-key code as the engine's portable KeyCode.  Most values are identical; the
// letters, Enter, Backspace, Tab and Pause differ.
inline KeyCode VcKeyFromVk(int vk)
{
    if (vk >= 'A' && vk <= 'Z') return static_cast<KeyCode>(vk - 'A' + 1);
    switch (vk)
    {
        case VK_RETURN: return KeyCode::KEY_ENTER;
        case VK_BACK:   return KeyCode::KEY_BACKSPACE;
        case VK_TAB:    return KeyCode::KEY_TAB;
        case VK_PAUSE:  return KeyCode::KEY_PAUSE;
        default:        return static_cast<KeyCode>(vk);
    }
}

// Key held.  The generic Shift / Ctrl / Alt codes match either side, as on Windows.
inline bool VcKeyDown(const KeyboardHandler& k, int vk)
{
    if (vk == VK_SHIFT)   return k.IsKeyPressed(KeyCode::KEY_SHIFT_LEFT) || k.IsKeyPressed(KeyCode::KEY_SHIFT_RIGHT);
    if (vk == VK_CONTROL) return k.IsKeyPressed(KeyCode::KEY_CTRL_LEFT)  || k.IsKeyPressed(KeyCode::KEY_CTRL_RIGHT);
    if (vk == VK_MENU)    return k.IsKeyPressed(KeyCode::KEY_ALT_LEFT)   || k.IsKeyPressed(KeyCode::KEY_ALT_RIGHT);
    return k.IsKeyPressed(VcKeyFromVk(vk));
}

// Running count of fresh presses of a key (used for loss-free edge detection).
inline uint32_t VcKeyPressCount(const KeyboardHandler& k, int vk)
{
    if (vk == VK_SHIFT)   return k.GetKeyPressCount(KeyCode::KEY_SHIFT_LEFT) + k.GetKeyPressCount(KeyCode::KEY_SHIFT_RIGHT);
    if (vk == VK_CONTROL) return k.GetKeyPressCount(KeyCode::KEY_CTRL_LEFT)  + k.GetKeyPressCount(KeyCode::KEY_CTRL_RIGHT);
    if (vk == VK_MENU)    return k.GetKeyPressCount(KeyCode::KEY_ALT_LEFT)   + k.GetKeyPressCount(KeyCode::KEY_ALT_RIGHT);
    return k.GetKeyPressCount(VcKeyFromVk(vk));
}

// ---------------------------------------------------------------- pointer and window queries
inline short GetAsyncKeyState(int vk)
{
    VectorPlatform::PointerState& p = VectorPlatform::g_pointer;
    bool down = false;
    // A mouse button reads as down if held now, or clicked since the last read.
    if (vk == VK_LBUTTON)      { down = p.left   || p.leftLatch;   p.leftLatch = false; }
    else if (vk == VK_RBUTTON) { down = p.right  || p.rightLatch;  p.rightLatch = false; }
    else if (vk == VK_MBUTTON) { down = p.middle || p.middleLatch; p.middleLatch = false; }
    else                       down = VcKeyDown(KeyboardHandler::GetInstance(), vk);
    return down ? static_cast<short>(-32768) : static_cast<short>(0);
}

// The game window always counts as the foreground window while it has focus.
#define GetForegroundWindow() (VectorPlatform::g_pointer.focused ? hwnd : static_cast<HWND>(nullptr))
// These shims return bool, not BOOL: Platform.h does not alias BOOL on Apple (the Objective-C SDK owns that name - a signed
// char), so a BOOL here would only compile when an ObjC header happened to be included first.  Callers only test the result.
inline bool GetCursorPos(POINT* p)
{
    p->x = static_cast<LONG>(VectorPlatform::g_pointer.x);
    p->y = static_cast<LONG>(VectorPlatform::g_pointer.y);
    return true;
}
inline bool ScreenToClient(HWND, POINT*) { return true; }          // coordinates are already window relative
inline bool GetClientRect(HWND, RECT* r)
{
    r->left = 0; r->top = 0;
    r->right = VectorPlatform::g_pointer.width; r->bottom = VectorPlatform::g_pointer.height;
    return true;
}

inline DWORD GetTickCount() { return static_cast<DWORD>(GetTickCount64()); }

// The output level meter is WASAPI only: the visualiser that reads it stays flat here.
inline bool SampleStereoOutputPeaks(float& left, float& right) { left = right = 0.0f; return false; }

constexpr UINT WM_CLOSE = 0x0010;
inline bool PostMessage(HWND, UINT msg, WPARAM, LPARAM) { if (msg == WM_CLOSE) g_cpgeQuitRequested.store(true); return true; }

// ---------------------------------------------------------------- MSVC CRT "secure" functions
#ifndef _TRUNCATE
    #define _TRUNCATE (static_cast<size_t>(-1))
#endif
#ifndef _countof
    template <typename T, size_t N> constexpr size_t VcCountOf(const T (&)[N]) { return N; }
    #define _countof(a) VcCountOf(a)
#endif

inline int localtime_s(std::tm* out, const std::time_t* t) { return localtime_r(t, out) ? 0 : errno; }

// Wide path -> UTF-8 (wchar_t is UTF-32 on these targets).
inline std::string VcUtf8(const wchar_t* w)
{
    std::string s;
    for (; w && *w; ++w)
    {
        const uint32_t c = static_cast<uint32_t>(*w);
        if (c < 0x80) s += static_cast<char>(c);
        else if (c < 0x800) { s += static_cast<char>(0xC0 | (c >> 6)); s += static_cast<char>(0x80 | (c & 63)); }
        else if (c < 0x10000) { s += static_cast<char>(0xE0 | (c >> 12)); s += static_cast<char>(0x80 | ((c >> 6) & 63)); s += static_cast<char>(0x80 | (c & 63)); }
        else { s += static_cast<char>(0xF0 | (c >> 18)); s += static_cast<char>(0x80 | ((c >> 12) & 63)); s += static_cast<char>(0x80 | ((c >> 6) & 63)); s += static_cast<char>(0x80 | (c & 63)); }
    }
    return s;
}
inline int _wfopen_s(FILE** f, const wchar_t* path, const wchar_t* mode)
{
    *f = std::fopen(VcUtf8(path).c_str(), VcUtf8(mode).c_str());
    return *f ? 0 : errno;
}

// Bounded copy: always terminates, truncating if needed.
inline int wcsncpy_s(wchar_t* d, size_t cap, const wchar_t* s, size_t count)
{
    if (!d || cap == 0) return EINVAL;
    size_t n = 0;
    while (s && s[n] && n < count && n + 1 < cap) { d[n] = s[n]; ++n; }
    d[n] = L'\0';
    return 0;
}
inline int wcscpy_s(wchar_t* d, size_t cap, const wchar_t* s) { return wcsncpy_s(d, cap, s, _TRUNCATE); }
template <size_t N> int wcscpy_s(wchar_t (&d)[N], const wchar_t* s) { return wcsncpy_s(d, N, s, _TRUNCATE); }
inline int wcscat_s(wchar_t* d, size_t cap, const wchar_t* s)
{
    const size_t n = std::wcslen(d);
    return n < cap ? wcsncpy_s(d + n, cap - n, s, _TRUNCATE) : EINVAL;
}
template <size_t N> int wcscat_s(wchar_t (&d)[N], const wchar_t* s) { return wcscat_s(d, N, s); }
// Bounded append of at most `count` characters; truncates to fit and always terminates.
inline int wcsncat_s(wchar_t* d, size_t cap, const wchar_t* s, size_t count)
{
    const size_t n = std::wcslen(d);
    return n < cap ? wcsncpy_s(d + n, cap - n, s, count) : EINVAL;
}
inline int _wcsicmp(const wchar_t* a, const wchar_t* b)
{
    for (;; ++a, ++b)
    {
        const wint_t x = std::towlower(*a), y = std::towlower(*b);
        if (x != y) return x < y ? -1 : 1;
        if (!x) return 0;
    }
}

// ---------------------------------------------------------------- wide printf with MSVC format rules
// In MSVC wide formats %s / %c mean WIDE text and %S means narrow; glibc and bionic read them
// the other way round.  The format is rewritten into a stack buffer (no heap use) before formatting.
inline int VcVswprintf(wchar_t* out, size_t cap, const wchar_t* fmt, va_list args)
{
    if (!out || cap == 0) return -1;
    wchar_t f[1024]; size_t n = 0;
    for (const wchar_t* p = fmt; *p && n + 8 < 1024; )
    {
        if (*p != L'%') { f[n++] = *p++; continue; }
        f[n++] = *p++;
        if (*p == L'%') { f[n++] = *p++; continue; }
        while (*p && std::wcschr(L"-+ #0123456789.*", *p) && n + 8 < 1024) f[n++] = *p++;
        bool narrow = false, wide = false;
        if (*p == L'h' && (p[1] == L's' || p[1] == L'c')) { narrow = true; ++p; }
        else if (*p == L'l' && (p[1] == L's' || p[1] == L'c')) { wide = true; ++p; }
        else if (p[0] == L'I' && p[1] == L'6' && p[2] == L'4') { f[n++] = L'l'; f[n++] = L'l'; p += 3; }
        else while (*p && std::wcschr(L"hlLzjt", *p) && n + 8 < 1024) f[n++] = *p++;
        if (*p == L's' || *p == L'c') { if (!narrow) f[n++] = L'l'; (void)wide; f[n++] = *p++; }
        else if (*p == L'S' || *p == L'C') { f[n++] = static_cast<wchar_t>(std::towlower(*p)); ++p; }
        else if (*p) f[n++] = *p++;
    }
    f[n] = L'\0';
    wchar_t tmp[2048];
    tmp[0] = L'\0'; tmp[2047] = L'\0';
    va_list copy; va_copy(copy, args);
    const int r = std::vswprintf(tmp, 2047, f, copy);
    va_end(copy);
    wcsncpy_s(out, cap, tmp, _TRUNCATE);
    const int len = static_cast<int>(std::wcslen(out));
    return (r < 0 || static_cast<size_t>(r) >= cap) ? -1 : len;
}
inline int VcSwprintf(wchar_t* out, size_t cap, const wchar_t* fmt, ...)
{
    va_list a; va_start(a, fmt); const int r = VcVswprintf(out, cap, fmt, a); va_end(a); return r;
}
template <size_t N> int VcSwprintfArr(wchar_t (&out)[N], const wchar_t* fmt, ...)
{
    va_list a; va_start(a, fmt); const int r = VcVswprintf(out, N, fmt, a); va_end(a); return r;
}
// _snwprintf_s(buffer, capacity, count, format, ...)
inline int _snwprintf_s(wchar_t* out, size_t cap, size_t count, const wchar_t* fmt, ...)
{
    const size_t limit = (count != _TRUNCATE && count + 1 < cap) ? count + 1 : cap;
    va_list a; va_start(a, fmt); const int r = VcVswprintf(out, limit, fmt, a); va_end(a); return r;
}
inline int _vsnwprintf_s(wchar_t* out, size_t cap, size_t count, const wchar_t* fmt, va_list args)
{
    const size_t limit = (count != _TRUNCATE && count + 1 < cap) ? count + 1 : cap;
    return VcVswprintf(out, limit, fmt, args);
}
// std::filesystem paths are narrow on these targets.
inline int _wfopen_s(FILE** f, const char* path, const wchar_t* mode)
{
    *f = std::fopen(path, VcUtf8(mode).c_str());
    return *f ? 0 : errno;
}

#define swprintf VcSwprintf
#define swprintf_s VcSwprintf

#endif // !PLATFORM_WINDOWS
