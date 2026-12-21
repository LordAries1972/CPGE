// VectorPlatform.h
//
// Pointer (mouse / touch) state shared between the Linux / Android event code in main.cpp and
// the vector games.  Windows reads the cursor straight from the OS, so nothing here is used
// there.  One writer (the event pump) and one reader (the game frame) run on the same thread,
// so plain data is enough: no locks and no allocation.
#pragma once

#include "Platform.h"

// CPGE_TOUCH_UI: the phone / tablet touch interface (on-screen stick + buttons, HUD menu, finger gestures) exists on Android AND iOS.
// Every touch-only code path in the games tests this one macro, never PLATFORM_ANDROID alone.
#if defined(PLATFORM_ANDROID) || defined(PLATFORM_IOS)
    #define CPGE_TOUCH_UI
#endif

#if !defined(PLATFORM_WINDOWS)
namespace VectorPlatform
{
    constexpr int kMaxTouches = 10;

    struct Touch
    {
        int   id = -1;                  // OS pointer id; -1 = free slot
        float x = 0.0f, y = 0.0f;       // window pixels
        bool  fresh = false;            // went down since the touch controller last looked
        bool  lifted = false;           // already released, but kept until the controller has seen it (quick tap)
    };

    struct PointerState
    {
        float x = 0.0f, y = 0.0f;       // cursor position in window pixels
        int   width = 1, height = 1;    // size of the game picture the coordinates belong to (what GetClientRect reports)
        int   windowWidth = 1, windowHeight = 1;    // whole window: the touch controls use it
        int   viewTop = 0, viewHeight = 0;          // Android portrait: the game picture's band inside the window (height 0 = whole window)
        bool  left = false, right = false, middle = false;
        bool  leftLatch = false, rightLatch = false, middleLatch = false;   // pressed since last read: a click shorter than one frame is still seen
        bool  focused = true;
        int   wheel = 0;                // wheel steps in Win32 units (120 per notch), drained by the games
        Touch touch[kMaxTouches];
    };

    inline PointerState g_pointer;

    // Record a mouse button change (1 = left, 2 = middle, 3 = right: the X11 numbering).
    inline void SetButton(int button, bool down)
    {
        if (button == 1) { g_pointer.left = down;   g_pointer.leftLatch   = g_pointer.leftLatch   || down; }
        if (button == 2) { g_pointer.middle = down; g_pointer.middleLatch = g_pointer.middleLatch || down; }
        if (button == 3) { g_pointer.right = down;  g_pointer.rightLatch  = g_pointer.rightLatch  || down; }
    }

    // Release a finger.  One the controller has not seen yet stays for one more frame.
    inline void Release(Touch& t)
    {
        if (t.fresh) t.lifted = true;
        else t.id = -1;
    }

    // Track one finger.  `down` false releases it.
    inline void SetTouch(int id, float x, float y, bool down)
    {
        Touch* free = nullptr;
        for (Touch& t : g_pointer.touch)
        {
            if (t.id == id) { if (down) { t.x = x; t.y = y; t.lifted = false; } else Release(t); return; }
            if (t.id < 0 && !free) free = &t;
        }
        if (down && free) { free->id = id; free->x = x; free->y = y; free->fresh = true; free->lifted = false; }
    }

    inline void ClearTouches()
    {
        for (Touch& t : g_pointer.touch) if (t.id >= 0) Release(t);
    }
}
#endif // !PLATFORM_WINDOWS
