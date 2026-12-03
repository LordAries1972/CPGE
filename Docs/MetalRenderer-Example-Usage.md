# MetalRenderer Class - Usage Guide

## Overview

`MetalRenderer` is the Metal renderer for macOS and iOS (macOS: `CAMetalLayer` on
`NSView`; iOS: `CAMetalLayer` on `UIView`). It owns the Metal device, command
queue, layer, render pipelines, the 2D overlay and the intro-movie blit path.
The platform-agnostic Metal code lives in `METALRenderer.cpp` /
`METAL_RenderFrame.cpp` / `METALModels.cpp`; the platform-specific code lives
in one file per platform (see below), following the same split as the
Vulkan/OpenGL renderers — the file *is* the platform, no guards inside.

## 2 December 2026 - Metal renderer created (macOS + iOS)

The Metal backend is a new subclass `MetalRenderer : public Renderer`
(`METALRenderer.h`, class `MetalRenderer` — the file/class spelling matches
every existing reference: `Renderer.h`, `GUIManager.h`, `FXManager.cpp`,
`SceneManager.h`). `RenderType = RT_Metal` (already in the `RendererType`
enum, `Renderer.h`). No new pure virtual was added to `Renderer` — the
backend implements the existing pure-virtual set only, so the four existing
backends are unaffected.

| File | Platform / role | What lives there |
|---|---|---|
| `METALRenderer.h` | Shared core (header) | `class MetalRenderer : public Renderer` — all pure-virtual overrides; Metal state as `void*` in the header (device/queue/layer, mirroring the `OpenGLRenderer.h` `void*` precedent: no Objective-C type ever appears in a `.h` included by pure C++); in-flight constant (3); descriptor/pipeline members; declarations of the per-platform-dispatched helpers (`CreateMetalLayer`, `RecreateMetalLayer`, `RenderPlatformOverlay`, `ReplayQueued2DBlits`, `RenderIntroMovie`, `LoadTextureFromFilePlatform`, text-backend hooks). Pure C++17 + vendored metal-cpp headers from `Metal/`. |
| `METALRenderer.cpp` | Shared core | `Initialize` (layer → device → queue → pipelines → depth → sync → fallback textures → shadow resources → overlay), `Cleanup` (reverse order), device/queue selection, pipeline creation (2D + 3D + MSAA variants), buffer/texture creation, shadow/planar/capture passes, `Resize`, `WaitForGPUToFinish` (`waitUntilCompleted` / `waitUntilScheduled`). This is the **one TU** that defines the metal-cpp implementation macros (`NS_PRIVATE_IMPLEMENTATION`, `CA_PRIVATE_IMPLEMENTATION`, `MTL_PRIVATE_IMPLEMENTATION`, `MTLFX_PRIVATE_IMPLEMENTATION`) before including the headers — no other TU in the tree defines them, or the link gets duplicate symbols. |
| `METAL_RenderFrame.cpp` | Shared core (frame loop) | `RenderFrame()` threaded loop (pacer → delta → acquire drawable → pre-passes → main pass with the two `ReplayQueued2DBlits` call sites → `RenderGamePlay` → overlay composite → `fxManager.Render()` → commit/present), `RenderGamePlay`, `RenderIntroMovie` dispatch. Reuses `FramePacer` unchanged — no display-link driver. |
| `METALModels.cpp` | Shared core (models) | Model loading / vertex+index buffers / texture upload for Metal (mirrors `VulkanModels.cpp` / `OpenGLModels.cpp`); MSL compile of the model shaders or loading of `.metallib`. |
| `METALCamera.h` | Shared core (camera) | Already referenced by `Renderer.h` — mirrors `VulkanCamera.h` / `OpenGLCamera.h` (view/proj, jump-animation interface used by `RenderFrame`). |
| `macos-metal-render.h/.cpp` | macOS | `CAMetalLayer` on `NSView`, layer creation/recreation, `drawableSize` on resize, CoreText text rasterisation, stb_image texture upload, fullscreen as borderless window (stub like Linux), `RenderPlatformOverlay`, `ReplayQueued2DBlits`, `RenderIntroMovie` (+ `UpdateFrame()` pump — the Phase C lesson: without it the intro movie never advances and the engine never leaves `SCENE_INTRO_MOVIE`). |
| `ios-metal-render.h/.cpp` | iOS | `CAMetalLayer` on `UIView`, rotation → `drawableSize` update (mirrors Android's window-refresh `RecreateSurface`), CoreText, same texture/blit/overlay hooks, always-fullscreen stubs. |

**What stays shared:** the `Renderer` base class, `RenderGamePlay` scene
switch, `g_Overlay2DCallback`, `AdaptiveQuality`, `FramePacer`, `VectorRender`
/ scene code, `Models` loading logic (buffer-fill code, not the GPU upload).
Metal state that is Apple-only lives in the per-platform files, never in the
shared header as a platform-specific member.

**How it works:** the shared core calls the per-platform helpers the Vulkan
core calls (`CreateMetalLayer`, `RecreateMetalLayer`, `RenderPlatformOverlay`,
`ReplayQueued2DBlits`, `RenderIntroMovie`, `LoadTextureFromFilePlatform`),
declared in `METALRenderer.h` and defined once per platform file. Inside the
per-platform files **no platform guards are needed** — the file itself is the
platform; the Apple build file list is the selector
(`Metal/CMakeLists.txt`).

**Device / queue / pipeline design (mirrors the Vulkan core):**

- **3 in-flight frames** (Metal's usual count; Vulkan uses 2), one
  `dispatch_semaphore_t` per frame, one `MTLCommandBuffer` per frame,
  `presentDrawable` per drawable. `CAMetalLayer.maximumFrameLatency` is set
  to the in-flight count (3).
- Device: `MTLCreateSystemDefaultDevice`, one `MTLCommandQueue`.
  `IsMetalSupported()` probes `MTLCreateSystemDefaultDevice() != nil` in the
  factory, analogous to the DX hardware probes.
- Swapchain: there is none — `CAMetalLayer` (`device`, `pixelFormat`,
  `drawableSize`, `maximumFrameLatency`, `displaySyncEnabled`),
  `nextDrawable`. Resize is a `drawableSize` update, not a swapchain
  recreation. Pixel format is `MTLPixelFormatBGRA8Unorm` (not `_sRGB` — the
  engine does its own colour handling in the shaders, matching the Vulkan
  `VK_FORMAT_B8G8R8A8_UNORM` choice; sRGB would double-convert).
- Pipelines: `MTLRenderPipelineState` (2D + 3D, MSAA variants via
  `sampleCount`), argument buffers / `MTLBuffer` bindings mirroring the
  Vulkan set/binding layout so the GLSL UBO structs can be shared. MSAA is
  fixed for the renderer's lifetime, as in Vulkan.
- Present path: `nextDrawable` → encode → `commit` → `presentDrawable`.
  `WaitForGPUToFinish` maps to `waitUntilCompleted` / `waitUntilScheduled`.

**How the build selects files:** `Metal/CMakeLists.txt` only (the Apple CMake
file). The root `CMakeLists.txt` and `Linux/CMakeLists.txt` are untouched —
the root file's only change is the one-line `FATAL_ERROR` message now
listing METAL. `.metal` files are never added to any C++ source list.

**How to work on one platform:** edit only that platform's file. A change to
the macOS layer path, for example, touches only `macos-metal-render.cpp` and
cannot affect iOS, Windows, Linux, or Android.

## Selecting Metal

On Apple, `Configuration::ValidateRendererForPlatform()` returns `0=OpenGL`
or `1=Metal` with a compiled-in fallback (mirroring the Linux/Android
switch — the old Apple `#else return 0;` is gone, so a Metal-only build with
`rendererType=0` in config no longer fails with "No valid renderer
selected"). The factory (`RendererFactory.cpp`, Apple arm) runs
`0=OpenGL / 1=Metal` with an `IsMetalSupported()` probe before creating the
renderer. `main.cpp` selects the renderer header the same way: Metal if
`__USE_METAL__`, else OpenGL if `__USE_OPENGL__`, else `#error` — the old
unconditional-OpenGL include is gone.

```cpp
// In GameConfig.cfg (set through the in-game config UI, never by hand —
// the file is checksum-protected):
//   "rendererType": 1     // 1 = Metal on Apple (0 = OpenGL)
```

Build it with the macOS driver (see `Docs/building-macos-system.md` for the
full guide):

```sh
Metal/cmake-build-macos.sh debug
Metal/cmake-build-ios.sh simulator debug
```

The renderer define is `-DRENDERER=METAL` → `__USE_METAL__` via
`target_compile_definitions` in the Apple CMake file. **Never uncomment the
`//#define __USE_METAL__` lines in `Includes.h`** — the define is injected by
CMake; `Includes.h` is never patched.

## Shaders (MSL)

`Assets/Shaders/` holds the `.metal` translations (`ModelVertex.metal`,
`ModelPixel.metal`, `Model2DQuad.metal`), translated from the GLSL pair —
same UBO layout (ConstantBuffer / LightBuffer / DebugBuffer /
GlobalLightBuffer / MaterialBuffer / EnvBuffer / ShadowBuffer, bindings
0–6), same light model (`ProcessLight`), same sampler slots
(diffuse/normal/ORM/AO/gloss/emissive). Two phases, in order:

1. **(First) Runtime-compile MSL strings** with `MTLDevice
   newLibraryWithSource:` — mirrors Vulkan's embedded-GLSL + runtime shaderc
   pattern. No build-time Metal toolchain step is needed for the first
   working frame. This is also what makes the Linux cross-compile route
   useful: a Linux-built binary plus shipped `.metal` sources runs on a Mac
   with no `.metallib` step at all.
2. **(Later) Pre-compile to `.metallib` at build time** (`xcrun -sdk <sdk>
   metal -c <shader>.metal -o <shader>.air` then `metallib`) as a build
   custom command guarded `if(RENDERER STREQUAL "METAL")`, with the
   `.metallib` bundled into the `.app` (`Resources/`). If the Metal compiler
   is absent the build must fail, not warn — unlike GLSL/SPIR-V there is no
   runtime Metal compiler in the engine.

## 60 fps

Target: 60 fps sustained (frame budget 16.67 ms), same bar as Windows.
`FramePacer` is reused unchanged in `METAL_RenderFrame.cpp` — same call
site, same `vectorTargetFps` (default 60). VSync comes from the
`CAMetalLayer` (`displaySyncEnabled`, the default), and in-flight limiting
from a semaphore sized to the frame count. Do **not** drive `RenderFrame()`
from `CVDisplayLink` (macOS) or `CADisplayLink` (iOS) — the engine's render
thread is owned by `ThreadManager` (`THREAD_RENDERER`) and `RenderFrame()`
internally loops under `RENDERER_IS_THREAD`; a display-link callback would
be a second driver fighting that loop. `AdaptiveQuality` adapts detail to
hold the cap (separate, complementary loop). Measurement is on Daniel's Mac
with Xcode Instruments → Metal System Trace; nothing about 60 fps can be
verified on the Linux VM.

## Recording under the 60 fps gate

The shared recording feature (config option `enableRecording`, Game Play tab
row, top-right menu toggle with dynamic naming, 60 fps gate — see
`Docs/ScreenRecorder-Example-Usage.md`) applies to Metal like every
platform: `METAL_RenderFrame.cpp` calls `RecordingGate::Update` once per
frame and consumes the latched stop request at the capture site. There is
**no Metal `CaptureFrame` overload in `ScreenRecorder.h` yet and no Apple
recording backend** — `StartRecording` returns `false` on Apple until a
backend lands (FFmpeg-via-Homebrew on macOS, or AVFoundation/VideoToolbox —
a separate design and Daniel's call). The gate is backend-independent by
design, so it is already in place when a backend arrives. No
`apple-screenrecorder.*` exists by design.

## Objective-C++ boundary

Pure C++ with metal-cpp suffices for the renderer; Objective-C++ (`.mm`) is
required wherever AppKit/UIKit APIs are called. The vendored `Metal/` tree
ships only Foundation + Metal + MetalFX + QuartzCore — no AppKit, UIKit,
MetalKit, CoreAnimation (beyond `CAMetalLayer`/`CAMetalDrawable`),
CoreGraphics or Cocoa headers. The `.mm` side (`AppleApp.mm`,
`apple-tts.mm`, `apple-movieplayer.mm`) creates the `CAMetalLayer` and
hands it across as a `void*`; the C++ core calls metal-cpp `CAMetalLayer`
APIs on it. No Objective-C type ever appears in a `.h` included by pure
C++. The render thread is a C++ thread, not an AppKit thread — it needs its
own `NSAutoreleasePool` per frame (`NS::AutoreleasePool`), one pool per
frame drained at frame end, in the per-platform file. No `MTKView`, no
`MTKTextureLoader` — the engine owns its window/view and its own texture
upload (stb_image, as on Linux/Android Vulkan).

## Verification status (2 December 2026)

**Not yet verified on a Mac.** No macOS/iOS build has compiled, no first
frame has presented, no 60 fps measurement exists — all of that needs
Daniel's Mac + Xcode (see `Docs/building-macos-system.md`, "What still needs
a Mac"). What has been verified on the Linux VM (2 December 2026):

- Host syntax check of one TU including all four metal-cpp umbrellas
  (`Foundation`, `QuartzCore`, `Metal`, `MetalFX`) with the
  private-implementation defines: `clang++ 18.1.3 -std=c++17 -fsyntax-only
  -fblocks -Wno-elaborated-enum-base -I Metal -I Metal/vendor -I
  Metal/vendor/host` — **passes, exit 0, no diagnostics**. (`g++` fails on
  the Objective-C Blocks syntax in `NSNotification.hpp` — a compiler limit,
  not a missing header; use Clang `-fblocks`.)
- Pure-C++ headers that avoid metal-cpp headers syntax-check clean on the
  host: `METALRenderer.h` (with `-D__USE_METAL__`), `METALCamera.h`,
  `macos-metal-render.h`, `ios-metal-render.h`, `AppleApp.h`,
  `RecordingGate.h`.
- Full Metal `.cpp` TUs syntax-check clean on the host (2 December 2026):
  `METALRenderer.cpp`, `METAL_RenderFrame.cpp`, `METALModels.cpp` — **0
  errors each** after the defect fixes and the metal-cpp naming sweep
  (see `Docs/building-macos-system.md`). This proves parsing and
  type-correctness against the vendored headers only — the real
  macOS/iOS compile + link still needs Daniel's Mac.
- SPIRV-Cross MSL generation: `glslangValidator` → SPIR-V →
  `spirv-cross --msl` produces MSL text for `ModelVertex.vert` and
  `ModelPixel.frag` — the shaders translate. This proves translation, not
  compilation; `.metallib` still needs Apple.
- osxcross cross-compile: **blocked — no SDK** (no osxcross, no packaged
  macOS SDK on the VM). Recorded as blocked, not as a pass or a fail.
- Guard audit G1–G13: passes (see `Docs/building-macos-system.md`).
- Linux + Android re-verification after the shared-file touches: see
  `Docs/building-macos-system.md` and `ReleaseInfo.md` (2 December 2026).

Host syntax checks of the full Metal `.cpp` files run on the host with the
vendored headers, but they cannot complete there: the vendor tree
deliberately does not ship the full SDK (`CoreText/CoreText.h`,
`CoreGraphics/CGDisplay.h` — real SDK headers, not shims), so those files
are verified by the Mac build. The same host checks surfaced real defects
— 5 host-check findings plus a 62-error metal-cpp naming sweep — and all
of them were fixed the same day (2 December 2026): **0 errors in each of
the three Metal TUs** (`clang++ -std=c++17 -fsyntax-only -fblocks
-Wno-elaborated-enum-base -D__APPLE__ -U__linux__ -D__USE_METAL__`, exit
0 each). See `Docs/building-macos-system.md`, "Verification status
(2 December 2026)", for the full list and the fix state. A Linux host
check is never presented as a Mac build, and a VM pass is never presented
as a Windows pass.

## Render Angle (2026-12-03, uncompiled)

With Settings > Video > Render Angle at 90 / 180 / 270 (desktop only), the Metal renderer draws the whole frame into an off-screen canvas and turns it into the window with one full-screen pass just before capture and present. At 90 / 270 `iOrigWidth` / `iOrigHeight` report the canvas size, which is portrait. At 0 nothing extra exists. See [RenderAngle-Example-Usage.md](RenderAngle-Example-Usage.md) for the design, the resize handling, pointer mapping and the interleave swap.
