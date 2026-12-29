#pragma once
// ====================================================================================================================================
//  VectorScript - vector outlines for EVERY script, taken from the fonts on the machine.
//
//  Shape(text) lays the string out (font fallback, joining for Arabic / Indic scripts, right-to-left order) and returns the outlines of
//  its letters as straight line segments, in em units with the baseline at y = 0 and y growing downwards.  The game draws them with its
//  own vector strokes.  Results are cached per string.
//  WINDOWS uses DirectWrite.  Elsewhere Shape returns nullptr for now and the caller uses the platform text renderer.
//  THREADS: call from the render thread only (no locking).
// ====================================================================================================================================
#include <string>
#include <vector>

namespace VectorScript
{
    struct Shape
    {
        std::vector<float> segments;       // x0, y0, x1, y1 per segment
        float width = 0.0f;                // advance width in em
    };

    // nullptr when outlines cannot be made (not Windows, or no font has the letters).  The pointer is valid until the next call.
    const Shape* Get(const std::wstring& text);
}
