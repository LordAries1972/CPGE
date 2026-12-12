# Render Angle - Example Usage

**Status: written 2026-12-03, not compiled yet.**

The **Render Angle** option (Settings > Video, the **first row** of DISPLAY AND RENDERER, "Render Angle:") turns the whole picture in 90 degree steps. It is for running the engine in an **arcade cabinet** (monitor mounted on its side) or a **table / cocktail cabinet** (screen upside down for the player opposite).

| Value | Name | Use |
|---|---|---|
| 0 | 0° (Normal) | Default. Nothing changes; no extra GPU work. |
| 1 | 90° (Vertical) | Picture turned 90° clockwise. The games get a **portrait** screen (taller than wide). |
| 2 | 180° (Table) | Picture upside down. Screen size unchanged. |
| 3 | 270° (Vertical) | Picture turned 90° anticlockwise. Portrait screen. |

* **Desktop only.** The row is shown, and the value used, on Windows, Linux and macOS (`CPGE_RENDER_ANGLE_SUPPORTED` in `RenderAngle.h`). Android and iOS always use 0, because phones and tablets already rotate their own screens.
* **Saved** in `GameConfig.cfg` as `renderAngle` (0 - 3). It is clamped on load and not part of the checksum, so older config files still load (they read as 0).
* **Live preview.** Moving the slider applies the angle at once (`RenderAngle::Latch`). Each renderer sees that the angle changed at the top of its next frame and rebuilds its frame targets for it (`ApplyRenderAngleChange`: DX11 / DX12 / Vulkan / Metal; inside `SyncRenderAngleGL` for OpenGL), so you can judge the fit straight away. **Confirming:** a new angle shows at once. For **5 seconds** you can look at it undisturbed (the row under the slider reads "New angle - have a look ... 5 s"). Then a **30-second countdown** asks "Keep this angle? Reverting in N s" with **Keep** and **Revert** buttons. If you do nothing, the last confirmed angle comes back by itself, like a desktop display change, so a picture that can't be read always recovers. Moving the slider again restarts the 5 seconds; moving it back to the confirmed angle cancels the countdown. The state lives in `CfgAnglePreview` (atomics: the slider and buttons set it, and the window's `onCustomRender` runs the timer). **Save** keeps whatever is showing, with no restart needed. **Close** cancels: the angle in use when the window opened comes back. When the screen turns between landscape and portrait, the configuration window re-centres itself on the new screen (its `onCustomRender` watches `iOrigWidth` / `iOrigHeight`).
* At start-up the saved value is latched once, before the first frame.

## Getting back to normal

* **Reset Angle button.** While an angle is in use (or has just been chosen), the configuration window shows a **Reset Angle** button at the right of the bottom row. It sets the angle to 0, saves `GameConfig.cfg` and restarts the program, the same way as Restart Game. At angle 0 the button is not shown.
* **Ctrl+Shift+Alt+R.** A complete reset of the program on any screen: the settings are saved, everything is shut down through the normal exit path (all resources released) and the program starts again from the very beginning.
* **Ctrl+Shift+Alt+0.** This does the same reset from the keyboard on Windows, Linux and macOS, even with a menu or the configuration window open. It is read straight from the keyboard handler, for when a rotated picture makes the pointer hard to use.
* Both use `RenderAngleResetAndRestart()` in `GUIConfigWindow.cpp`.
* By hand: set `"renderAngle": 0` in `GameConfig.cfg`.

## How it works (all renderers)

1. The whole frame (3D, 2D vectors, GUI, FX, D2D overlays) is drawn into an off-screen **canvas** instead of the window. At 90 / 270 the canvas is the window size with width and height **swapped**.
2. `iOrigWidth` / `iOrigHeight` and the camera report the **canvas**, so every game lays itself out for a portrait screen the same way it would on a real vertical arcade monitor. `config.myConfig.aspectRatio` and the resolution settings keep describing the physical monitor.
3. Just before the frame is captured and presented, **one full-screen triangle** copies the canvas into the real back buffer, with the pixel position turned to match the angle. The copy is an exact one-texel-per-pixel `Load` / `texelFetch`, with no filtering and no blur.
4. Recordings (HOME key and high-score archive) capture the back buffer **after** the turn, so a video shows what the screen shows.

Cost at angle 1 - 3: one extra colour target the size of the window, plus one full-screen copy per frame (well under 0.2 ms on desktop GPUs). Cost at angle 0: none. None of the extra objects are created and every renderer draws straight to the back buffer as before.

| Renderer | Canvas | Rotate pass | Where |
|---|---|---|---|
| DirectX 11 | `m_angleCanvasTex`; `GetFrameBuffer()` replaces every `GetBuffer(0)` used for drawing (3D RTV, D2D surface, MSAA copy / resolve) | `PresentRenderAngle()` before the recorders | `DX11Renderer.cpp`, `DXRenderFrame.cpp` |
| DirectX 12 | each frame context's `renderTarget` is the canvas, `swapBuffer` the real buffer (`AcquireFrameBuffer()`); the DX11On12 / D2D wrap uses the canvas | `PresentRenderAngle()`: its own small command list, both resources PRESENT -> ... -> PRESENT | `DX12Renderer.cpp`, `DX12RenderFrame.cpp` |
| OpenGL | `m_angleFBO` (RGBA8 + DEPTH24_STENCIL8); the main pass binds `MainFramebufferGL()` instead of 0 | `PresentRenderAngleGL()` after `Flush2D()` | `OpenGLRenderFrame.cpp` |
| Vulkan | one canvas image per swapchain image; the main framebuffers use it | `RecordRenderAngle()`: extra render pass after the main pass, in the same command buffer | `VULKAN_Renderer.cpp`, `VULKAN_RenderFrame.cpp` |
| Metal (macOS) | `m_angleCanvas`; the main pass renders / resolves into it | `EncodeRenderAngle()`: second encoder before `presentDrawable` | `METALRenderer.cpp`, `METAL_RenderFrame.cpp` |

If a renderer cannot make its canvas or rotate shader (out of memory, no shaderc on a Vulkan build, ...), it logs an error, sets the angle back to 0 for that run, and renders unrotated instead of showing a black screen.

### Resizes

The resize and display-mode paths still work in physical sizes. Each renderer then switches the size-dependent targets over to the canvas:

* DX11 / DX12: `SyncRenderAngleTargets()` at the top of each frame (two compares when the size has not changed).
* OpenGL: `SyncRenderAngleGL()`. Whenever `iOrigWidth` / `iOrigHeight` no longer match the canvas it published, that value is taken as the new physical size.
* Vulkan: `CreateSwapChain()` swaps `m_swapchainExtent`. `m_anglePresentExtent` keeps the real size, and swapchain re-creation always passes `PresentWidthVK()` / `PresentHeightVK()`.
* Metal: `ApplyRenderAngleSize()` in `Initialize()` and `Resize()`.

## Pointer / mouse input

Mouse positions arrive in window pixels. `RenderAngle::WindowToCanvas()` is the exact reverse of the rotate pass:

* GUI / menus: `RenderAnglePointerToCanvas()` (`main.cpp`) maps the raw cursor (before any clamp) in the Windows, Linux and macOS pointer handlers. It works through fractions of the pointer's own space, then scales to the canvas size (`renderer->iOrigWidth` / `iOrigHeight`), so it stays right when the back buffer and the window differ in size. The pointer space is:
  * Windows: `GetClientRect` of the game window (never `winMetrics`, which some mode switches fill with the canvas size);
  * Linux: the output size the renderer published (`RenderAngle::SetPresentSize`, set by all five renderers);
  * macOS: the view's backing-pixel size, which `AppleApp.mm` reports with every mouse event (`AppleApp_SetPointerSpace`). `ClientToCanvas` uses the same space for the games on macOS.
* Games that read the cursor themselves (`GetCursorPos` + `ScreenToClient` + `GetClientRect`, or the `VectorCompat.h` shims) call `RenderAngle::ClientToCanvas(p, rc)` straight after. It maps the point and swaps the client rect, so the usual `p.x * W / clientWidth` scaling still holds. Used in `ChPollMouse` (Chess), `SoPollMouse` (Soldier On), `RtPollMouse`, the Radio Panel, the AI frame cursor and the overlay button in `main.cpp`.

New code that reads the cursor this way must call `RenderAngle::ClientToCanvas()` as well.

```cpp
POINT p{}; RECT rc{};
GetCursorPos(&p); ScreenToClient(hwnd, &p); GetClientRect(hwnd, &rc);
RenderAngle::ClientToCanvas(p, rc);          // no-op at 0 deg
const float mx = p.x * W / float(rc.right - rc.left);
```

## Interleave and Render Angle

**Horiz Interleave** and **Vert Interleave** (Video tab, VECTOR SYSTEM) name lines on the **physical monitor**, not on the game canvas:

| Render Angle | Horiz Interleave blacks out ... | Vert Interleave blacks out ... |
|---|---|---|
| 0° / 180° | every 2nd canvas ROW | every 2nd canvas COLUMN |
| 90° / 270° | every 2nd canvas COLUMN | every 2nd canvas ROW |

So "Horiz" always gives horizontal scan lines on the cabinet's screen, and "Vert" always gives vertical ones, whatever the angle. The swap is one line in `main.cpp` (`horiz = vectorInterleaveH != RenderAngle::SwapsAxes()`), so the strips stay a single batched fill.

## Rotation table (for new shaders)

Window uv (u, v), top-left origin, mapped to canvas uv (s, t):

| Angle | s | t |
|---|---|---|
| 0 | u | v |
| 1 (90° CW) | v | 1 - u |
| 2 (180°) | 1 - u | 1 - v |
| 3 (270° CW) | 1 - v | u |

OpenGL (bottom-left origin for both the FBO and the window, v' = 1 - v): angle 1 `s = 1 - v'`, `t' = u`; angle 2 `s = 1 - u`, `t' = 1 - v'`; angle 3 `s = v'`, `t' = 1 - u`.

## Notes / limits

* OpenGL: the canvas FBO is single-sample. A multisampled default framebuffer (if the pixel format asked for one) no longer smooths the 3D at angles 1 - 3; the vector games' own anti-aliasing is unaffected.
* A window resized to exactly the swapped size of the previous canvas (OpenGL only) is not seen as a resize until the next size change. This is harmless and extremely unlikely.

## Base resolution (2026-12-07, not compiled yet)

A fixed **1176 x 864** internal resolution for desktop builds, so GPU cost stays flat at 1440p / 4K. It reuses the Render Angle canvas and present pass.

* `RenderAngle::kBaseW` / `kBaseH` = 1176 / 864. `RenderAngle::GetLayout(winW, winH, mode)` returns the canvas size and the picture rectangle (letterbox / pillarbox) inside the window. It is the one place the maths lives.
* **Window larger than the base in either direction:** the canvas is 1176 x 864 (swapped at 90 / 270). The present pass scales it up into the largest 49:36 rectangle that fits the window, with black bars and a 4-tap bilinear filter. The rectangle is never stretched.
* **Window at or below the base:** the canvas is the window and the pass is the exact 1:1 copy it always was.
* **Mode:** renderers keep a *mode* in `m_angle`: bits 0-1 = the angle, bit 2 = base resolution on. `RenderAngle::Mode()` is that value, `Get()` is still the plain angle (0-3) the Video tab shows. Mode 0 still means "no canvas". If a renderer cannot build its canvas it calls `RenderAngle::Disable()`, which turns off both angle and base resolution for that run.
* **Setting:** `"baseResolution": 1` in `GameConfig.cfg` (default on, 0 = render at the window's size). It is read when the renderer starts, so a change needs a restart. It is not part of the checksum. There is no Video tab row for it yet.
* **Present shaders** (all baked with the angle; the rectangle is passed as 4 floats): DX11 recompiles its pixel shader when the rectangle changes (window resize only), DX12 uses 4 root constants (b0), Vulkan a fragment push constant, OpenGL the `uRect` uniform (y from the bottom), Metal `setFragmentBytes`. The bilinear filter is 4 `Load` / `texelFetch` calls, so no sampler state is needed.
* **Pointer:** `WindowToCanvas`, `WindowToCanvasClamped`, `ClientToCanvas` and `RenderAnglePointerToCanvas` (main.cpp) work through fractions of the picture rectangle, so clicks land on the right pixel with bars and rotation together. The pointer is clamped onto the canvas over the black bars.
* **Known limit (OpenGL):** the canvas is rebuilt when `iOrigWidth` / `iOrigHeight` stop matching the canvas. Resizing a scaled window to exactly 1176 x 864 is not seen as a resize, so the physical size stays stale until the next real resize.
