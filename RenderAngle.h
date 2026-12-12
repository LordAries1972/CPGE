#pragma once
// ---------------------------------------------------------------------------------------------------------------
// RenderAngle.h  -  "Render Angle" display option (Video tab), desktop platforms only.
// ---------------------------------------------------------------------------------------------------------------
// Lets the engine run inside an arcade cabinet (monitor turned on its side) or a cocktail / table cabinet (screen
// upside down for the second player).  The setting is config.myConfig.renderAngle:
//     0 = 0 deg (normal)   1 = 90 deg clockwise   2 = 180 deg   3 = 270 deg clockwise (90 deg anticlockwise)
//
// HOW IT WORKS (identical in every renderer - DX11, DX12, OpenGL, Vulkan, Metal):
//   * The whole frame (3D, 2D, GUI, FX) is drawn into an off-screen "canvas" colour target instead of the window.
//     At 90 / 270 the canvas is the window size with width and height SWAPPED, so the games see a real portrait
//     screen (iOrigWidth x iOrigHeight report the canvas, the camera aspect is portrait) exactly like an arcade
//     monitor mounted vertically.  At 180 the canvas is the window size.
//   * Just before capture / present ONE full-screen triangle copies the canvas into the real back buffer with the
//     texture coordinates rotated.  Cost: one extra colour target (window-sized) and one full-screen copy per frame
//     (about 0.1 ms on any desktop GPU).  At angle 0 none of this exists - the renderers draw straight to the back
//     buffer exactly as before, so the default path has zero extra cost.
//   * Video recordings capture the back buffer AFTER the rotate pass, so a recording shows what the screen shows.
//   * Mouse / pointer positions arrive in window pixels and are mapped into canvas pixels with WindowToCanvas(), so
//     the GUI and pointer-driven games keep working at every angle.
//
// LATCHING: the angle is read from the config ONCE when a renderer initialises (Latch()) and stays fixed until the
// next video restart.  Changing it in the Video tab sets "needs video restart", like the renderer / display mode.
// Mobile builds (Android / iOS) never latch anything but 0 - the phone already rotates its own screen.
//
// BASE RESOLUTION (added 2026-12-07): the same canvas also gives the engine a FIXED INTERNAL RESOLUTION.  When the window is larger than
// kBaseW x kBaseH (1176 x 864) in either direction, the canvas is 1176 x 864 (swapped at 90 / 270) instead of the window size, so the GPU
// cost of everything drawn (3D, vector polygons, GUI, FX) stays the same at 1440p / 4K.  The rotate pass then scales the canvas up into the
// largest 49:36 rectangle that fits the window (letterbox / pillarbox, black bars, nothing stretched) with a 4-tap bilinear filter.
// At or below the base size the canvas is the window and the pass is the exact 1:1 copy it always was.  Config key "baseResolution" (1 = on).
// The renderers hold a MODE in m_angle: bits 0-1 = the angle, bit 2 = base resolution on.  Mode 0 (angle 0, base off) still means "no canvas".
//
// ROTATION CONVENTION (used by every rotate shader):  window uv (u, v), v = 0 at the top  ->  canvas uv (s, t)
//     angle 0 : s = u      t = v
//     angle 1 : s = v      t = 1 - u        (picture turned 90 deg clockwise; canvas top edge lies on the right)
//     angle 2 : s = 1 - u  t = 1 - v
//     angle 3 : s = 1 - v  t = u            (picture turned 90 deg anticlockwise; canvas top edge lies on the left)
// OpenGL (bottom-left origin for both the FBO and the window, uv' = (u, 1 - v)) gives the equivalent table
//     angle 1 : s = 1 - v'  t' = u      angle 2 : s = 1 - u  t' = 1 - v'      angle 3 : s = v'  t' = 1 - u
// ---------------------------------------------------------------------------------------------------------------

#include <algorithm>

// Desktop ("major computer") builds are the only ones that expose and honour the option.
#if defined(PLATFORM_WINDOWS) || defined(PLATFORM_LINUX) || (defined(PLATFORM_MACOS) && !defined(PLATFORM_IOS))
    #define CPGE_RENDER_ANGLE_SUPPORTED 1
#else
    #define CPGE_RENDER_ANGLE_SUPPORTED 0
#endif

namespace RenderAngle
{
    // Display names for the Video tab slider (index = config value).
    inline const wchar_t* Name(int angle)
    {
        static const wchar_t* const kNames[4] = { L"0° (Normal)", L"90° (Vertical)", L"180° (Table)", L"270° (Vertical)" };
        return kNames[angle & 3];
    }

    // The fixed internal ("base") resolution every desktop window larger than this is rendered at, then scaled up.
    constexpr int kBaseW = 1176;
    constexpr int kBaseH = 864;

    // Process-wide latched angle.  A function-local static keeps this header-only without an ODR clash.
    inline int& LatchedRef() { static int s_angle = 0; return s_angle; }
    // Base resolution: the user's setting (config.myConfig.baseResolution, set by Configuration after it loads) and a one-way "a renderer could
    // not build its canvas, run unscaled for the rest of this run" switch (Disable()).
    inline bool& BaseOnRef()       { static bool s_on = true; return s_on; }
    inline bool& BaseDisabledRef() { static bool s_off = false; return s_off; }
    inline bool BaseWanted()
    {
        #if CPGE_RENDER_ANGLE_SUPPORTED
            return BaseOnRef() && !BaseDisabledRef();
        #else
            return false;                                                       // phones / tablets draw at their own screen size
        #endif
    }

    // The MODE the renderers keep in m_angle: the angle in bits 0-1, "base resolution" in bit 2.  Non-zero = a canvas and a present pass exist.
    inline int Mode() { return (LatchedRef() & 3) | (BaseWanted() ? 4 : 0); }

    // Called once by each renderer's Initialize() with config.myConfig.renderAngle (and by the Video tab while previewing).  Returns the MODE.
    inline int Latch(int configValue)
    {
        #if CPGE_RENDER_ANGLE_SUPPORTED
            LatchedRef() = configValue & 3;
        #else
            (void)configValue;
            LatchedRef() = 0;                                                   // phones / tablets rotate natively
        #endif
        return Mode();
    }

    // A renderer that cannot create its canvas / present pass calls this: angle AND base resolution are switched off for the rest of the run
    // so the game still draws (unrotated, unscaled) instead of showing a black screen.  Returns 0 (the "no canvas" mode).
    inline int Disable()
    {
        LatchedRef() = 0;
        BaseDisabledRef() = true;
        return 0;
    }

    // The PHYSICAL output size (back buffer / drawable / swapchain image) published by the running renderer whenever it changes.  The
    // pointer mapping uses it on Linux / macOS, where the pointer arrives in the same pixels as that output.  0 = not published yet.
    inline int& PresentWRef() { static int s_w = 0; return s_w; }
    inline int& PresentHRef() { static int s_h = 0; return s_h; }
    inline void SetPresentSize(int w, int h) { PresentWRef() = w; PresentHRef() = h; }
    // macOS: the size of the view in the pointer's own pixels (backing pixels), reported with every mouse event by AppleApp.mm.  The pointer
    // mapping prefers it there, because the drawable can be a different size from the view.  0 = not reported.
    inline float& PointerSpaceWRef() { static float s_w = 0.0f; return s_w; }
    inline float& PointerSpaceHRef() { static float s_h = 0.0f; return s_h; }

    // The angle the renderer is SHOWING right now.  Get() is the requested angle (the Video tab changes it at once); each renderer applies a
    // change at the top of its next frame and then reports the angle on screen here.  Everything that must match the PICTURE - the pointer
    // mapping and the interleave axis - uses the shown angle, so input can never be turned while the picture is not.
    inline int& ShownRef() { static int s_shown = 0; return s_shown; }
    inline void SetShown(int mode) { ShownRef() = mode & 7; }                   // the renderer's MODE (angle + base-resolution bit)
    inline bool ShownSwapsAxes() { return (ShownRef() & 1) != 0; }

    inline int  Get()       { return LatchedRef() & 3; }                        // the ANGLE (0..3): what the Video tab slider shows and saves
    inline bool Active()    { return Mode() != 0; }                             // canvas + present pass in use (rotated and / or base resolution)
    inline bool SwapsAxes() { return (LatchedRef() & 1) != 0; }                 // 90 / 270: portrait canvas

    // WHERE THE PICTURE GOES.  For a window winW x winH and a MODE: the canvas size (the game's screen) and the rectangle of the window the
    // canvas is shown in (physical pixels, before rotation).  Scaled = the base-resolution case (window larger than kBaseW x kBaseH).
    struct Layout { int canvasW, canvasH, rectX, rectY, rectW, rectH; bool scaled; };
    inline Layout GetLayout(int winW, int winH, int mode)
    {
        Layout L = { winW, winH, 0, 0, winW, winH, false };
        int pw = winW, ph = winH;                                               // the picture's PHYSICAL size (before the 90 / 270 swap)
        if ((mode & 4) != 0 && winW > 0 && winH > 0 && (winW > kBaseW || winH > kBaseH))
        {
            // The largest kBaseW : kBaseH rectangle that fits the window (letterbox / pillarbox), even-sized so the interleave lines stay paired.
            if (static_cast<long long>(winW) * kBaseH >= static_cast<long long>(winH) * kBaseW) { L.rectH = winH; L.rectW = static_cast<int>(static_cast<long long>(winH) * kBaseW / kBaseH); }
            else                                                                                { L.rectW = winW; L.rectH = static_cast<int>(static_cast<long long>(winW) * kBaseH / kBaseW); }
            L.rectW = (std::max)(2, L.rectW & ~1);
            L.rectH = (std::max)(2, L.rectH & ~1);
            L.rectX = (winW - L.rectW) / 2;
            L.rectY = (winH - L.rectH) / 2;
            pw = (std::min)(L.rectW, kBaseW);                                   // never render MORE than the base size (a thin window gets less)
            ph = (std::min)(L.rectH, kBaseH);
            L.scaled = true;
        }
        if ((mode & 1) != 0) { L.canvasW = ph; L.canvasH = pw; }                // 90 / 270: portrait canvas
        else                 { L.canvasW = pw; L.canvasH = ph; }
        return L;
    }

    // Window (physical back buffer) size -> canvas (logical game screen) size.
    template <typename T>
    inline void CanvasSize(T winW, T winH, T& canvasW, T& canvasH)
    {
        const Layout L = GetLayout(static_cast<int>(winW), static_cast<int>(winH), Mode());
        canvasW = static_cast<T>(L.canvasW);
        canvasH = static_cast<T>(L.canvasH);
    }

    // Window pixel position (top-left origin) -> canvas pixel position (top-left origin).  Inverse of the rotate
    // pass, so a click lands on the same game pixel the player sees under the cursor.  winW / winH = client size.
    inline void CanvasUv(int angle, float u, float v, float& s, float& t);       // (defined below)
    inline void WindowToCanvas(float wx, float wy, float winW, float winH, float& cx, float& cy)
    {
        // Through fractions of the picture rectangle: the same maths as the present shaders, so it is exact for rotation AND for the scaled
        // base-resolution picture (bars outside the rectangle give u / v outside 0..1, i.e. positions outside the canvas).
        const int mode = ShownRef();                                            // the mode on screen (see ShownRef)
        const Layout L = GetLayout(static_cast<int>(winW + 0.5f), static_cast<int>(winH + 0.5f), mode);
        const float u = (wx - static_cast<float>(L.rectX)) / static_cast<float>(L.rectW);
        const float v = (wy - static_cast<float>(L.rectY)) / static_cast<float>(L.rectH);
        float s, t;
        CanvasUv(mode, u, v, s, t);
        cx = s * static_cast<float>(L.canvasW);
        cy = t * static_cast<float>(L.canvasH);
        // NOT clamped: callers that test "is the cursor inside the window" still see outside positions as outside.
    }

    // Same mapping, clamped into the canvas - for the GUI mouse position, which must always be on screen.
    inline void WindowToCanvasClamped(float wx, float wy, float winW, float winH, float& cx, float& cy)
    {
        WindowToCanvas(wx, wy, winW, winH, cx, cy);
        const Layout L = GetLayout(static_cast<int>(winW + 0.5f), static_cast<int>(winH + 0.5f), ShownRef());
        cx = (std::max)(0.0f, (std::min)(cx, static_cast<float>(L.canvasW) - 1.0f));
        cy = (std::max)(0.0f, (std::min)(cy, static_cast<float>(L.canvasH) - 1.0f));
    }

    // For game code that reads the cursor as client pixels plus the client rect (GetCursorPos + ScreenToClient +
    // GetClientRect on Windows, or the VectorCompat.h shims elsewhere): converts BOTH to canvas space in place, so the
    // usual "p * W / clientWidth" scaling keeps working at every angle.  Works with POINT / RECT or any look-alike.
    // No-op at 0 deg.
    template <typename TPoint, typename TRect>
    inline void ClientToCanvas(TPoint& p, TRect& rc)
    {
        if (ShownRef() == 0) return;                                            // the angle on screen (see ShownRef)
        #if defined(PLATFORM_APPLE)
            // macOS: the pointer is in the view's backing pixels - make the rect that same space (AppleApp.mm reports it with every mouse event).
            if (PointerSpaceWRef() > 0.0f && PointerSpaceHRef() > 0.0f)
            {
                rc.left = 0; rc.top = 0;
                rc.right  = static_cast<decltype(rc.right)>(PointerSpaceWRef());
                rc.bottom = static_cast<decltype(rc.bottom)>(PointerSpaceHRef());
            }
        #endif
        const float w = static_cast<float>(rc.right - rc.left), h = static_cast<float>(rc.bottom - rc.top);
        float cx = 0.0f, cy = 0.0f;
        WindowToCanvas(static_cast<float>(p.x), static_cast<float>(p.y), w, h, cx, cy);
        p.x = static_cast<decltype(p.x)>(cx);
        p.y = static_cast<decltype(p.y)>(cy);
        // The rectangle becomes the CANVAS (swapped at 90 / 270, 1176 x 864 when scaled), so "p * W / clientWidth" lands on a canvas pixel.
        const Layout L = GetLayout(static_cast<int>(w + 0.5f), static_cast<int>(h + 0.5f), ShownRef());
        rc.right  = rc.left + static_cast<decltype(rc.right)>(L.canvasW);
        rc.bottom = rc.top  + static_cast<decltype(rc.bottom)>(L.canvasH);
    }

    // Canvas uv for a window uv in a TOP-LEFT origin convention (D3D, Vulkan, Metal).  See the table above.
    inline void CanvasUv(int angle, float u, float v, float& s, float& t)
    {
        switch (angle & 3)
        {
            case 1:  s = v;        t = 1.0f - u; break;
            case 2:  s = 1.0f - u; t = 1.0f - v; break;
            case 3:  s = 1.0f - v; t = u;        break;
            default: s = u;        t = v;        break;
        }
    }
}
