# GPU 2D drawing on Windows (2026-11-30, uncompiled)

Filled shapes are queued as triangles and drawn by the graphics card instead of being built one at a time by Direct2D.

## Use
```cpp
const bool gpu2d = r.BeginGpu2D();      // false: this back-end has no such path, keep drawing as before
// ... DrawFilledPolygon / Batch, DrawRectangle, DrawCircle, DrawFilledEllipse, DrawLine, DrawCurve ...
if (gpu2d) r.EndGpu2D();
```
`Overlay` (main.cpp) does this for **every scene**, from the background to the attract-mode overlay. `FillPolygonsDirect` replaces `FillPolygonsBatched` while it is active.

To put one scene back on Direct2D while chasing a drawing fault:
```cpp
const bool gpu2d = (sceneIndex != kStreetScene) && r.BeginGpu2D();
```

## Back-ends
| Renderer | Path | Text, textures, blits inside the bracket |
|---|---|---|
| DirectX 11 | `DX11Gpu2D.inl` + `Gpu2DShapes.inl` | The queue is flushed first, so order is kept. Each flush has a cost. |
| DirectX 12 | `DX12Gpu2D.inl` (native Direct3D 12) + `Gpu2DShapes.inl` | As DirectX 11; a flush also hands the back buffer from Direct2D to Direct3D 12 and back. |
| Vulkan | `Vulkan2DQueue.inl` | Always appear on top of the queued shapes. Refused during replay video. |
| OpenGL | none needed: ALL its 2D is batched (see OpenGLRenderer-Example-Usage.md, "Batched 2D") | `BeginGpu2D()` returns false; order is always kept (the stream flushes before every texture change). |

## Clip rectangles
`PushClipRect` / `PopClipRect` work inside the bracket. On DirectX 11 / 12 each push or pop with queued shapes causes a flush.

## Differences from Direct2D
* A batch of overlapping translucent shapes is **not** merged: overlaps blend twice (shadows or glows can look stronger).
* DirectX 11 / 12 soften edges (anti-aliasing on) only on opaque shapes at least 3 px across. Vulkan softens them when multisampling is off.
* Vulkan drops shapes beyond `kVk2DMaxVertices` per frame (a warning is logged). DirectX 11 / 12 draw and refill instead.

## Exact-pixel fills: VectorAAOffScope (2026-12-03, uncompiled)
`VectorAA.h` gained `g_vectorAAOff` and `VectorAAOffScope`. While a scope is alive, `VectorAAEnabled()` / `VectorMSAAEnabled()` return false and `VectorSeamStroke()` returns 0, and the GPU-2D queues (`Gpu2DShapes.inl`, `Vulkan2DQueue.inl`) skip their 1-pixel edge feather. The INTERLEAVE overlay (Video tab: Horiz / Vert Interleave) draws its 1-pixel black strips inside one: with Anti-Aliasing + MSAA on, the seam hairline stroked round every strip had widened each into its neighbour, giving doubled black lines (most visible in Racing).
