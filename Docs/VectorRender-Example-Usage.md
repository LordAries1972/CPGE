# VectorRender - Example Usage

## Overview

`VectorRender.h` is the engine-level half of what used to live inside
the vector demo in `main.cpp`. It contains no game and no scene code:
`MyVR::MyVectorRender` (camera, projection, mesh submission, world
polygons, drop shadows, floor, explosion drawing, the quality governor
and the final sort + batched fill) and `MyVectorText` (the vector-stroke
text routines — the glyph table, animated banners and 7-segment
numbers). Everything is drawn through
`Renderer::DrawFilledPolygon` / `DrawFilledPolygonBatch`, so it runs
unchanged on DirectX 11, DirectX 12, OpenGL and Vulkan. Nothing here
touches the window, input or sound.

Dependencies: `Vectors.h` (`MyVector`, `Mat3`, `Rect2` …),
`VectorShapes.h` (`Mesh`, `Shade`), `Renderer.h`,
`MathPrecalculation.h`.

**Revised 8 Dec 2026 (finish).** This document is new. The DMD
(dot-matrix display) helpers in `MyVectorText` landed 8 Dec 2026 for
the Classic Pinball top HUD and are documented here first — they are
engine-generic, header-inline, and reusable by any game. The rest of
this document covers the text routines only; the `MyVectorRender`
pipeline is documented where it is used (Classic Pinball:
`Docs/ClassicPinball-Example-Usage.md`, chapter 12).

## Table of Contents

1. [Per-frame usage](#1-per-frame-usage)
2. [Vector-stroke text](#2-vector-stroke-text)
3. [Dot-matrix display (DMD) text](#3-dot-matrix-display-dmd-text)
4. [Complete worked example: a DMD score panel](#4-complete-worked-example-a-dmd-score-panel)
5. [Best practices](#5-best-practices)

---

## 1. Per-frame usage

```cpp
#include "VectorRender.h"

MyVR::MyVectorRender& vr = MyVR::MyVectorRender::Instance();
vr.UpdateQualityFromConfig(dt);                      // once a frame: applies the Video tab's Vector options live
vr.BeginFrame(W, H);                                 // clears the queues, sets the projection
vr.ApplyCamera(target, pitchDeg, yawDeg, distance);
vr.SubmitMesh(mesh, MyGeom::Mat3::FromQuat(q), scale, pos, colour);   // as many as you like
vr.Flush(renderer);                                  // far-to-near sort, then one batched fill per run of equal colour
```

Text needs no `BeginFrame` — any 2D pass can call it:

```cpp
MyVectorText::DrawBanner(renderer, L"GAME OVER", cx, cy, 48.0f, colour, time, age);
MyVectorText::DrawNumber(renderer, score, 6, x, y, 28.0f, colour, time, 0.0f);
```

---

## 2. Vector-stroke text

`MyVectorText` draws text as line strokes in a unit box
(x −0.3..0.3, y −0.5..0.5). One glyph holds up to 12 strokes (the @
sign needs all of them). The stroke table covers A–Z (lower case maps
to the capitals), `:`, `-`, `.`, `,` and the symbols
`! @ # $ % ^ & * ( ) _ + = < > ; ' " / ? ` ~`
(`GetSymbolGlyph`); `GetGlyph` returns `nullptr` for spaces and
unknown characters (callers skip them).

```cpp
// VectorRender.h — namespace MyVectorText
const Glyph* GetGlyph(wchar_t c);
float SinW(float radians);   // table sine with an O(1) wrap, for animations that never stop
void TextF(Renderer& r, float x, float y, const MyColor& col, float size, const wchar_t* fmt, ...);
void DrawVectorText(Renderer& r, const std::wstring& text, float x, float y,
                    float h, const MyColor& col, bool centered = false);
void DrawUiText(Renderer& r, const std::wstring& text, float x, float y, float h,
                const MyColor& col, bool centered = false, float maxWidth = 0.0f);
void DrawBanner(Renderer& r, const wchar_t* text, float cx, float cy, float h,
                const MyColor& col, float time, float age, float maxWidth = 0.0f);
void DrawNumber(Renderer& r, int value, int digits, float x, float y, float h,
                const MyColor& col, float time, float pop);
```

- `DrawUiText` is the clear UI text for the vector windows: origin
  snapped to whole pixels, thinner strokes at small sizes, square
  stroke caps so corners join cleanly, a little more letter spacing,
  and a soft dark shadow so the text stays readable over the animated
  backdrop. `maxWidth` > 0 shrinks the text (never below 55 %) so a
  long label cannot run into the control beside it. `x` is the left
  edge (centre when centered), `y` the vertical centre.
- `DrawBanner` animates: letters drop in one after another, then bob,
  swing about their vertical axis, pulse and flicker like a vector
  monitor. Each stroke is drawn three times (wide dim glow, body
  colour, thin white-hot core). `cx, cy` = centre of the whole word,
  `h` = letter height, `time` = running clock, `age` = seconds since
  the banner first appeared.
  `maxWidth` > 0 shrinks the whole banner so it fits that many pixels
  (there is no minimum size). The default 0 leaves `h` unchanged. To keep
  a banner centred and on screen:

```cpp
MyVectorText::DrawBanner(renderer, msg, screenW * 0.5f, screenH * 0.3f, 40.0f,
                         colour, time, age, screenW * 0.92f);
```
- `DrawNumber` is a 7-segment number built from stroke quads,
  swaying in 3D: `digits` columns (leading zeros are dimmed), `pop`
  0..1 enlarges it when points score.

---

## 3. Dot-matrix display (DMD) text

Added 8 Dec 2026 (finish, Classic Pinball top HUD). Engine-generic,
reusable by any game: a classic pinball dot-matrix display. Each
character is a 5-wide × 7-tall dot grid (the classic DMD grid); each
lit dot is a small filled square with a brighter centre, so it reads
as one LED. Unlit dots are drawn very dim, so the matrix itself stays
visible like a real display. Characters not in the font render as a
blank (never garbage); lower case maps to the capitals. Layout is
uniform: one dot pitch between dot centres, one pitch between
character cells (advance 6 pitches), so every line shares one grid.
`pitch` is the dot-to-dot distance in pixels; `maxWidth` > 0 shrinks
the pitch (never below 55 %) so a line cannot run off the panel. `x`
is the left edge (centre when centered), `y` the top of the 7-row
grid. Each helper is defined exactly once, header-inline, in
`VectorRender.h`.

### 3.1 The font — `DotGlyphFor`

```cpp
// VectorRender.h — namespace MyVectorText
struct DotGlyph { wchar_t ch; uint8_t row[7]; };
inline const DotGlyph* DotGlyphFor(wchar_t c);
```

Returns the 7 row bytes for a character (bit 4 = leftmost dot), or
`nullptr` for a space / unknown character (callers still advance one
cell). The font has 42 glyphs: 0–9, A–Z, `/` `.` `-` `,` `:` `'`.
That covers every character in all 54 Classic Pinball table names
(including the apostrophe in DRAGON'S ROOST), all 7 mode names and
all 10 challenge names. If your text needs a character outside the
font, add a `DotGlyph` row to `kDotFont` — do not work around it in
the caller, or the line will draw blank where the character should
be. Lowercase input maps to capitals inside `DotGlyphFor`, so callers
never need to uppercase.

### 3.2 Measuring — `DotTextWidth` / `DotFitPitch`

```cpp
inline float DotTextWidth(const std::wstring& text, float pitch);
inline float DotFitPitch(const std::wstring& text, float pitch, float maxWidth);
```

`DotTextWidth` is `text.size() * 6 * pitch − pitch` — no trailing
gap. `DotFitPitch` returns the pitch a line needs to fit `maxWidth`
(for right-aligned lines): the requested pitch when the line already
fits, otherwise the pitch scaled down to fit, never below 55 % of the
requested pitch. Pass `maxWidth <= 0` and the pitch is returned
unchanged. Use the pair together for right-aligned text: fit the
pitch, measure the width at the fitted pitch, subtract from the right
edge.

### 3.3 Drawing — `DrawDotText` / `DrawDotNumber`

```cpp
inline void DrawDotText(Renderer& r, const std::wstring& text, float x, float y,
                        float pitch, const MyColor& col,
                        bool centered = false, float maxWidth = 0.0f);
inline void DrawDotNumber(Renderer& r, int value, int digits, float x, float y,
                          float pitch, const MyColor& col,
                          bool centered = false, float pop = 0.0f);
```

`DrawDotText` draws the DMD line itself. A lit dot is a filled
square 0.72 × pitch with a brighter centre 0.30 × pitch (the
centre colour is the line colour + 110 per channel, clamped to 255);
an unlit dot is the same square at colour / 10 — very dim, but
present, so the matrix grid reads even where nothing is lit.
`DrawDotNumber` draws a fixed-digit score with leading zeros dimmed
(to a quarter of the colour), as `DrawNumber` does, and `pop` 0..1
enlarges it slightly (pitch × (1 + 0.12 × pop), clamped). Both return
immediately on an empty line or a pitch ≤ 0.5 — a zero pitch draws
nothing, it does not divide by zero.

---

## 4. Complete worked example: a DMD score panel

A dark panel with a large centred score and a label under it — the
same calls the Classic Pinball top HUD makes (`PnDrawHud`,
`PinballRender.inl`), stripped to the DMD part:

```cpp
#include "VectorRender.h"

void DrawDmdScorePanel(Renderer& r, float w, int score, float pop,
                       const std::wstring& label)
{
    // The panel: dark glass, thin accent frame, inset inside its band.
    const float px0 = 8.0f, py0 = 5.0f, px1 = w - 8.0f, py1 = 61.0f;
    const MyColor accent(255, 176, 32, 255);       // classic DMD amber frame
    r.DrawRectangle(Vector2(px0, py0), Vector2(px1 - px0, py1 - py0), accent, true);
    r.DrawRectangle(Vector2(px0 + 1.5f, py0 + 1.5f),
                    Vector2(px1 - px0 - 3.0f, py1 - py0 - 3.0f),
                    MyColor(14, 10, 6, 255), true);                 // dark glass

    const MyColor amber(255, 176, 32, 255);       // the score, classic DMD amber
    const MyColor amberSoft(255, 196, 96, 255);   // small lines, a touch softer

    // Score: 9 dot-matrix digits at pitch 5.4 (37.8 tall), centred.
    // DotTextWidth(9 x '0', 5.4) = 286.2 px wide.
    const float scorePitch = 5.4f * (1.0f + 0.12f * pop);
    const float scoreW = MyVectorText::DotTextWidth(std::wstring(9, L'0'), scorePitch);
    MyVectorText::DrawDotNumber(r, score, 9, w * 0.5f - scoreW * 0.5f,
                                py0 + (py1 - py0 - 7.0f * scorePitch) * 0.5f,
                                5.4f, amber, false, pop);

    // Label, fitted so it cannot run into the score.
    const float leftX = 20.0f;
    const float colW = (w * 0.5f - scoreW * 0.5f - 12.0f) - leftX;
    MyVectorText::DrawDotText(r, label, leftX, 11.0f, 2.8f, amberSoft, false, colW);

    // A right-aligned line: fit the pitch, measure at the fitted pitch,
    // subtract from the right edge.
    const std::wstring mode = L"MODE: RAMP RUSH";
    const float p = MyVectorText::DotFitPitch(mode, 2.8f, colW);
    MyVectorText::DrawDotText(r, mode,
                              (w - 20.0f) - MyVectorText::DotTextWidth(mode, p),
                              36.0f, p, amberSoft);
}
```

---

## 5. Best practices

- **Check the font before you ship a string.** If a character is not
  in the 42-glyph font it draws blank — silent, not an error. Add the
  glyph to `kDotFont` (`VectorRender.h`) rather than swapping the
  character in the caller.
- **Fit, then measure, then place.** For right-aligned or centred
  lines, call `DotFitPitch` first and `DotTextWidth` at the *fitted*
  pitch; measuring at the requested pitch and drawing at the fitted
  one misplaces the line.
- **Keep one grid per panel.** Every line on a panel should share the
  same pitch family (one hero pitch, one small pitch) so the dots
  line up vertically like a real DMD. Mixing arbitrary pitches looks
  like two different displays.
- **Do not use `DrawDotText` for long prose.** It is a display font:
  42 glyphs, no lowercase forms, no word wrap. UI sentences belong
  in `DrawUiText`; the DMD is for scores, labels and short status
  lines.
- **Unproven on hardware.** The DMD helpers are verified in host
  stub harnesses only (g++ 13.3.0, C++17); the look on real hardware
  — dot size, amber colour, dim-dot visibility — is still to prove
  on Daniel's Windows machine (Classic Pinball finish, 8 Dec 2026).

## Capturing vector drawing as 3D geometry

`SetCapture(fn, user)` hands every mesh face and world polygon (world space, with its colour) to `fn` instead of culling and queueing it. A game can use it to turn a vector scene into lit 3D models (see `g_Scene3DActive`, DirectX 11).

```cpp
static void Take(void* user, const MyVector* pts, int n, const MyColor& colour) { /* collect the polygon */ }
vr.SetCapture(Take, &myData);
DrawScene(vr);
vr.SetCapture(nullptr, nullptr);
```
