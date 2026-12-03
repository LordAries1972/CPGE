# About CPGE — Cross Platform Gaming Engine

**Author:** Daniel J. Hobson — Melbourne, Australia  
**Current Build:** v1.0.2273<br>
**Language:** C++17  
**License:** Free-to-Use (Attribution Required) — See [Licensing](#39-licensing)

Street Thug source follow-up: wanted patrol radar contacts, three marked
safehouses, cached building floors, garage task fixes, combat supplies, elevated
freeway ramps and visual polish are described in [the game guide](StreetThug-Example-Usage.md).
Soldier On/Street Thug performance changes remain uncompiled; 60 FPS needs a new
manual gameplay measurement.

---

## Table of Contents

1. [Introduction](#1-introduction)
2. [About the Author](#2-about-the-author)
3. [Project Philosophy & Design Principles](#3-project-philosophy--design-principles)
4. [Platform & Operating System Support](#4-platform--operating-system-support)
5. [Build System & Compilation](#5-build-system--compilation)
   - [5.1 Prerequisites](#51-prerequisites)
   - [5.2 Directory Layout](#52-directory-layout)
   - [5.3 cmake-build.bat — The Primary Build Script](#53-cmake-buildbat--the-primary-build-script)
   - [5.4 Renderer Selection — How It Works End to End](#54-renderer-selection--how-it-works-end-to-end)
   - [5.5 Debug vs Release Configurations — Compiler Flags in Detail](#55-debug-vs-release-configurations--compiler-flags-in-detail)
   - [5.6 CMakeLists.txt — Structure and Role](#56-cmakeliststxt--structure-and-role)
   - [5.7 Debug vs Release — Behavioural Differences at Runtime](#57-debug-vs-release--behavioural-differences-at-runtime)
   - [5.8 Visual Studio IDE Builds](#58-visual-studio-ide-builds)
   - [5.9 HLSL Shader Pre-Compilation](#59-hlsl-shader-pre-compilation)
   - [5.10 Output Executables](#510-output-executables)
   - [5.11 Adding New Source Files](#511-adding-new-source-files)
   - [5.12 Build Troubleshooting](#512-build-troubleshooting)
6. [Renderer Architecture — Multi-Backend Overview](#6-renderer-architecture--multi-backend-overview)
   - [6.1 The Renderer Abstract Base Class](#61-the-renderer-abstract-base-class)
   - [6.2 Shared Slot Layout](#62-shared-slot-layout)
   - [6.3 DirectX 11 Renderer](#63-directx-11-renderer)
   - [6.4 DirectX 12 Renderer](#64-directx-12-renderer)
   - [6.5 OpenGL Renderer](#65-opengl-renderer)
   - [6.6 Vulkan Renderer](#66-vulkan-renderer)
   - [6.7 RendererFactory — Instantiation and Hardware Checking](#67-rendererfactory--instantiation-and-hardware-checking)
7. [Shader Management System](#7-shader-management-system)
   - [7.1 Why a Dedicated Shader Manager Is Needed](#71-why-a-dedicated-shader-manager-is-needed)
   - [7.2 Core Data Structures](#72-core-data-structures)
   - [7.3 Shader Loading and Compilation Pipeline](#73-shader-loading-and-compilation-pipeline)
   - [7.4 Shader Program Linking](#74-shader-program-linking)
   - [7.5 Error Handling — Colour-Coded Fallback Shader](#75-error-handling--colour-coded-fallback-shader)
   - [7.6 Hot-Reloading (Debug Builds)](#76-hot-reloading-debug-builds)
   - [7.7 Thread Safety](#77-thread-safety)
   - [7.8 Integration with Engine Subsystems](#78-integration-with-engine-subsystems)
   - [7.9 Shader File Naming Convention](#79-shader-file-naming-convention)
   - [7.10 Statistics and Diagnostics](#710-statistics-and-diagnostics)
8. [Camera System](#8-camera-system)
9. [Scene Management System](#9-scene-management-system)
10. [3D Model System](#10-3d-model-system)
11. [GLTF Animation System](#11-gltf-animation-system)
12. [FBX Importer](#12-fbx-importer)
13. [FBX Animation System](#13-fbx-animation-system)
14. [Lighting System](#14-lighting-system)
15. [Material & Texture System (PBR)](#15-material--texture-system-pbr)
16. [Visual FX Manager](#16-visual-fx-manager)
17. [Threading System](#17-threading-system)
18. [IO Loader Thread](#18-io-loader-thread)
19. [Sound Effects Manager (SoundManager)](#19-sound-effects-manager-soundmanager)
20. [Music Playback — XMMODPlayer](#20-music-playback--xmmodplayer)
21. [Media Player — WinMediaPlayer](#21-media-player--winmediaplayer)
22. [Text-to-Speech Manager (TTSManager)](#22-text-to-speech-manager-ttsmanager)
23. [Input Systems](#23-input-systems)
    - [23.1 Keyboard Handler](#231-keyboard-handler)
    - [23.2 Joystick & GamePad System](#232-joystick--gamepad-system)
24. [Physics Engine](#24-physics-engine)
25. [Mathematics Precalculation System](#25-mathematics-precalculation-system)
26. [Networking Manager](#26-networking-manager)
27. [Gaming AI System](#27-gaming-ai-system)
28. [Script Manager](#28-script-manager)
29. [File I/O System (FileIO)](#29-file-io-system-fileio)
30. [Configuration System (GameConfig.cfg)](#30-configuration-system-gameconfigcfg)
31. [Exception Handler & Debug System](#31-exception-handler--debug-system)
32. [Console Window](#32-console-window)
33. [GUI System (GUIManager)](#33-gui-system-guimanager)
34. [Screen Recorder](#34-screen-recorder)
35. [Compression System (PUNPack)](#35-compression-system-punpack)
36. [Randomiser Utility (MyRandomizer)](#36-randomiser-utility-myrandomizer)
37. [Blender Add-Ons](#37-blender-add-ons)
38. [Steam Integration (Future)](#38-steam-integration-future)
39. [Licensing](#39-licensing)
40. [Contact & Contributions](#40-contact--contributions)
41. [Donations and Support](#41-donations-and-support)

---

## 1. Introduction

The **Cross Platform Gaming Engine (CPGE)** is a real-time, modular, high-performance game and multimedia engine written entirely in **C++17**, authored from the ground up by **Daniel J. Hobson** of Melbourne, Australia. Every line of engine code — from the graphics backends and audio mixers to the physics solver and compression routines — has been designed, written, and maintained entirely in-house, with no external wrapper libraries whatsoever. The sole exceptions are the platform store SDKs for Steam, Google Play, and the iOS App Store (mandatory for commercial distribution, not for development), and the MIT-licensed `nlohmann/json` parser used exclusively for configuration file I/O.

---

### 1.1 What Is CPGE?

At its core, CPGE is a complete, self-contained software foundation for building 2D and 3D games and interactive applications. It provides every system a developer needs to go from a blank project to a running, interactive game — without requiring any external game engine, middleware, or third-party framework.

Unlike commercial engines that abstract away the underlying APIs behind a proprietary editor and runtime, CPGE gives developers **direct, transparent access** to every subsystem. There are no hidden layers, no opaque scripting VMs sitting between your code and the hardware, and no licensing fees tied to your game's revenue. You work with clearly documented C++ classes that expose exactly what they do and why.

CPGE is not a visual editor or a drag-and-drop tool — it is a **programmer's engine**. Scenes are defined by GLTF 2.0 files authored in Blender (or any compatible DCC tool), game logic is written in C++17 (or optionally driven by `.cgs` scene scripts), and all configuration is managed through a human-readable JSON file (`GameConfig.cfg`). This approach keeps the engine transparent, version-control-friendly, and free of proprietary binary formats.

---

### 1.2 Multi-Backend Rendering Architecture

CPGE targets the complete spectrum of modern graphics APIs in a **single unified codebase**. The same engine source compiles and runs against four separate rendering backends:

| Backend | API | Primary Platform |
| --- | --- | --- |
| DirectX 11 | Direct3D 11, Direct2D 1.1, DirectWrite | Windows |
| DirectX 12 | Direct3D 12, 11on12, Direct2D 1.3 | Windows |
| OpenGL | OpenGL 4.x via GLEW | Windows, Linux, macOS |
| Vulkan | Vulkan 1.x, shaderc | Windows, Linux, Android |

This is achieved through a **conditional-compilation strategy** rather than runtime virtual dispatch in hot paths. When you build for DirectX 11, the compiler includes only the DX11 source code and links only the DX11 libraries — OpenGL, Vulkan, and DX12 code is not present in that binary at all. This means each backend binary is as lean and optimal as if it had been written exclusively for that API, while still sharing the full body of game-logic, audio, physics, networking, and scripting code.

The renderer selection is made once, at build time, by passing a flag to `cmake-build.bat` (see [Section 5](#5-build-system--compilation)). The result is four separate executables — one per backend — any of which can run the same game content without modification to the game's code or assets.

---

### 1.3 What CPGE Provides Out of the Box

A developer starting a new project with CPGE immediately has access to all of the following, fully integrated and ready to use:

#### Rendering & Graphics

- Four complete rendering backends (DX11, DX12, OpenGL, Vulkan) with identical game-facing APIs.
- Physically Based Rendering (PBR) material system with metallic-roughness workflow, 9 texture slots (diffuse, normal, metallic, roughness, AO, environment, gloss, emissive, shadow).
- Real-time shadow mapping with PCF (Percentage Closer Filtering) soft shadows.
- Directional, point, and spot lights with animation (flicker, pulse, strobe).
- 2D sprite rendering with a priority-ordered blit queue — for HUD, menus, and overlays.
- High-quality text rendering via DirectWrite on Windows (and a CPU fallback on other platforms).
- Full-screen visual effects (fades, particles, starfields, warp tunnels, text scrollers).

#### Asset Pipeline

- In-house GLTF 2.0 parser for `.gltf` and `.glb` scene files — no external importer needed.
- In-house FBX importer for assets from Maya, 3ds Max, and similar tools.
- Wavefront OBJ / MTL support for simpler geometry.
- Binary geometry cache (`cache.dat`) that eliminates re-parsing on subsequent runs.
- Blender add-ons that enforce correct export settings for the engine.

#### Audio

- DirectSound-based SFX system with priority queuing, cooldowns, fade-in, and stereo balance.
- Full XM (Extended Module / Fast Tracker 2) music player — handles pattern-based sequencing, 32 channels, and all standard XM effects entirely in software.
- MP3 / M4A streaming via Windows Media Foundation.
- In-game video playback (H.264 MP4 cutscenes) decoded to a fullscreen texture.
- Text-to-speech via the OS TTS engine for accessibility and developer diagnostics.

#### Game Logic

- Physics engine: rigid body motion, collision detection (AABB, sphere, continuous), ragdoll, projectiles, particle physics, audio Doppler.
- Networking: TCP/UDP dual-protocol, session auth, extensible command dispatch, checksum-validated packets.
- AI: real-time player behaviour analysis and adaptive enemy strategy generation.
- Scene scripting: `.cgs` text scripts with variables, loops, labels, jumps, and C++ function callbacks.
- Input: keyboard handler (hotkeys, combinations, AI logging) and joystick / gamepad (2D/3D modes, deadzone, remappable buttons).

#### Infrastructure

- Thread manager with named threads, RAII locks, graceful shutdown sequencing.
- Asynchronous asset loader thread (keeps the render thread at 60 fps during loads).
- Asynchronous file I/O with priority queue and PUNPack decompression integration.
- In-house lossless compression (PUNPack) for assets and network packets.
- Anti-tamper checksummed configuration file (JSON).
- Exception handler that writes annotated call-stack crash logs to disk on any fault.
- In-game developer console for live log viewing and command execution.
- Built-in screen recorder to MP4 (H.264 video + AAC audio via WASAPI loopback).
- Full GUI system (windows, buttons, sliders, tabs, input fields) rendered via Direct2D.

---

### 1.4 How the Engine Starts Up

Understanding the engine's startup sequence helps developers know where to insert their own initialisation code and why the order matters.

When the executable launches, the following sequence occurs:

1. **WinMain / main entry point** (`main.cpp`) — creates the OS window, initialises COM (`CoInitializeEx`), and reads `GameConfig.cfg` (or creates it with defaults if missing). The checksum is verified; a failed checksum resets configuration to defaults before proceeding.

2. **RendererFactory** instantiates the correct renderer class based on `rendererType` in the configuration. On Windows this is always one of `DX11Renderer`, `DX12Renderer`, `OpenGLRenderer`, or `VulkanRenderer` — whichever was compiled in.

3. **Renderer initialisation** — the renderer creates the device, swap chain, render-target view, depth-stencil view, the Direct2D/DirectWrite overlay layer, and all fixed-pipeline state objects (blend states, depth-stencil states, rasteriser states, samplers, root signatures/descriptor heaps on DX12). Shader files are loaded and compiled by the `ShaderManager` as part of this step.

4. **Subsystem initialisation** (in dependency order):
   - `ThreadManager` — starts the named-thread registry and creates all mutex objects.
   - `ExceptionHandler` — installs the OS-level crash hook.
   - `SoundManager` — initialises DirectSound, pre-loads the WAV SFX library.
   - `XMMODPlayer` — opens the first XM file from the playlist and prepares the mixing buffer.
   - `GUIManager` — loads all 2D UI textures, constructs the default GUI layout.
   - `FXManager` — initialises the effects queue and compiles FX shaders.
   - `LightsManager` — creates the GPU light constant buffer.
   - `SceneManager` — checks for `cache.dat`; if present, restores geometry from cache; if absent, marks that the first scene parse will write a fresh cache.
   - `NetworkManager` (if `__USE_NETWORKING__` defined) — binds sockets, starts the network receive thread.
   - `GamingAI` (if `__USE_GAMINGAI__` defined) — loads the persisted behaviour model (if any) and starts the AI analysis thread.
   - `ScriptManager` (if `__USE_SCRIPT_MANAGER__` defined) — prepares the script parser and registers built-in C++ engine functions.

5. **IO Loader Thread starts** — the `IOLoaderThread` begins running on `THREAD_LOADER`. It immediately enters the first scene's load sequence: parse the GLTF scene file (or restore from cache), upload all model geometry to GPU buffers, bind textures, configure lights, set up the default camera, start the intro music, and signal `bLoadComplete`.

6. **Render loop begins** — `main.cpp` enters the `WM_PAINT`-driven render loop. Each frame:
   - Delta time is computed from `std::chrono::high_resolution_clock`.
   - Input is polled (`KeyboardHandler`, `Joystick`).
   - Physics is updated (`Physics::Update(deltaTime)`).
   - AI state is updated (`GamingAI::Update(deltaTime)`) if enabled.
   - Script per-frame rules are evaluated (`ScriptManager::Update(deltaTime)`) if enabled.
   - FX effects are advanced (`FXManager::Update(deltaTime)`).
   - The renderer's `RenderFrame()` is called — this draws the 3D scene, overlays the FX layer, then the 2D Direct2D GUI layer, and finally calls `Present()` on the swap chain.

7. **Scene transitions** — when a scene change is requested, the IO Loader Thread is signalled. It waits for the current frame to finish (`bIsRendering` drain), then tears down the current scene's GPU resources, loads the next scene, and signals ready. The render loop seamlessly continues rendering whatever is loaded.

8. **Shutdown** — on `WM_CLOSE` / `WM_DESTROY`, all threads are signalled to stop via `ThreadManager` in reverse dependency order, GPU fences are drained, COM objects are released, and the updated `GameConfig.cfg` is written to disk before process exit.

---

### 1.5 Display Mode Initialization — Window Creation, DPI, and Screen Modes

The way `main.cpp` sets up the window, configures the display mode, and starts the renderer threads follows a precise, non-negotiable sequence. Every step exists because at least one thing breaks if it is moved, skipped, or reordered. This section explains what happens, why it is ordered the way it is, and what will fail if any part of it is changed carelessly.

---

#### 1.5.1 The Three Display Modes

The engine supports three display modes, selected via `config.myConfig.displayMode`:

| Value | Mode | Description |
| --- | --- | --- |
| `0` | **Windowed** | Fixed bordered window. The configured client resolution is fitted proportionally into the selected monitor's work area when necessary; render targets use the confirmed client pixels. |
| `1` | **Borderless Fullscreen** | The window's decorations are stripped (`WS_POPUP`), then `SetWindowPos` expands it to cover the entire monitor. The DXGI swap chain remains in windowed mode internally. This is Microsoft's recommended default for Windows 10 and 11. |
| `2` | **Exclusive Fullscreen** | DXGI takes direct, exclusive ownership of the display output via `SetFullscreenState(TRUE)`. The display hardware is reprogrammed to the exact resolution and refresh rate specified in the config. No other application can render to the screen while exclusive ownership is held. |

All three modes are applied by a single call — `renderer->SetDisplayMode()` — which reads the three config values and routes to the correct internal path. The rest of `main.cpp` does not branch on the display mode after this call; the renderer owns the mode state completely.

---

#### 1.5.2 Step 1 — DPI Awareness Must Be Set Before Any Window Is Created

The very first platform-specific action in `WinMain` (after reading the configuration file) is calling `ConfigureProcessDpiAwareness()`. This is not optional and cannot be moved later.

```cpp
DisableProcessWindowsGhosting();
ConfigureProcessDpiAwareness();
```

`ConfigureProcessDpiAwareness()` attempts `DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2` (Windows 10 1703+), falls back to `DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE` (Windows 10 RTM), and finally falls back to the legacy `SetProcessDPIAware()` for older builds. Once set, this flag is process-wide and permanent — it cannot be changed after the first window is created.

**Why it must come first:** On monitors scaled at 150% or 200% (common on high-DPI laptops and 4K monitors), Windows reports window and monitor dimensions in one of two coordinate spaces: *logical pixels* (scaled down by the DPI factor) or *physical pixels* (the actual hardware pixel count). Without DPI awareness set:

- `CreateWindowEx` creates the window using logical coordinates.
- DXGI, WGL, and the Vulkan surface allocator all work in physical coordinates.
- The result is a window that occupies only the top-left quarter (or smaller fraction) of the screen, because the swap chain fills the full physical resolution while the window occupies only the logical-pixel area.

With `PER_MONITOR_AWARE_V2` active, every Win32 API — `GetClientRect`, `AdjustWindowRect`, `SetWindowPos`, `GetSystemMetrics` — returns physical pixels, matching the frame sizes that DXGI, WGL, and Vulkan expect.

`DisableProcessWindowsGhosting()` is called immediately before to suppress Windows' "ghosting" behaviour — the OS normally draws a semi-transparent frozen copy of the window if the message loop stops responding for more than a few seconds. During exclusive fullscreen transitions, the renderer's message loop can pause briefly while DXGI reprograms the display hardware. Without ghosting disabled, Windows overlays a frozen ghost image on top of the transition, which is visually incorrect.

---

#### 1.5.3 Step 2 — The Window Is Always Created as Windowed First

Regardless of the configured display mode, the window is always created with `WS_WINDOWED_FIXED` — a fixed-size windowed style with no resize border and no maximise button:

```cpp
static constexpr DWORD WS_WINDOWED_FIXED = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;

hwnd = CreateWindowEx(0, lpDEFAULT_NAME, MY_WINDOW_TITLE, WS_WINDOWED_FIXED,
    CW_USEDEFAULT, CW_USEDEFAULT, wndOuterW, wndOuterH,
    nullptr, nullptr, hInstance, nullptr);
```

The outer dimensions are computed so the **client area** exactly matches the configured resolution. `AdjustWindowRect` is called with `WS_WINDOWED_FIXED` (not `WS_OVERLAPPEDWINDOW`) so the title bar and border thickness used in the calculation matches the actual style — a mismatch here causes a one-pixel or several-pixel discrepancy between the client area and the swap chain back buffer.

**Why always create windowed first, even for exclusive fullscreen?** All four rendering backends have a hard requirement:

- **DirectX 11 / DirectX 12:** DXGI's `CreateSwapChain` / `CreateSwapChainForHwnd` requires a valid `HWND`. The swap chain must be created in windowed mode; it cannot be created directly in exclusive fullscreen mode. Microsoft explicitly documents this: *"Do not use the swap chain to create a full screen window. Always use `SetFullscreenState` to transition to full screen mode after creating the swap chain in windowed mode."*
- **OpenGL:** WGL context creation (`wglCreateContextAttribsARB`) requires a window that has a valid Win32 device context (DC). The DC is obtained from the `HWND`. Additionally, `CS_OWNDC` must be set on the window class for OpenGL so the DC is persistent. None of this is possible without a live windowed `HWND`.
- **Vulkan:** `vkCreateWin32SurfaceKHR` requires a valid `HINSTANCE` and `HWND`. The surface is created against the window; the swap chain is then created against the surface. Again, this must be a real, visible window before the Vulkan surface can be allocated.

In all four cases, attempting to operate on the display directly without first creating a windowed `HWND` is either unsupported by the API or produces undefined behaviour. The window must exist and be visible before the renderer's `Initialize()` is called.

---

#### 1.5.4 Step 3 — winMetrics Override for Exclusive Fullscreen Before Renderer Initialisation

For exclusive fullscreen (mode `2`), a critical correction is applied to `winMetrics` immediately after calling `sysUtils.GetWindowMetrics()`:

```cpp
// GetWindowMetrics reads the just-created windowed window, so in fullscreen exclusive
// mode it returns the windowed size (e.g. 800x600) rather than the target resolution.
// Override the client dimensions from config immediately so every subsystem initialised
// before SetFullExclusive() — including renderer->Initialize() — sees the correct target.
if (config.myConfig.displayMode == 2)
{
    winMetrics.width         = config.myConfig.resolutionWidth;
    winMetrics.height        = config.myConfig.resolutionHeight;
    winMetrics.clientWidth   = config.myConfig.resolutionWidth;
    winMetrics.clientHeight  = config.myConfig.resolutionHeight;
    winMetrics.borderWidth   = 0;
    winMetrics.titleBarHeight = 0;
}
```

**Why this is necessary:** `GetWindowMetrics()` reads the actual OS dimensions of the window just created — which is the windowed size (configured client resolution with title bar and borders added). In exclusive fullscreen, the target back-buffer will be at the configured `resolutionWidth × resolutionHeight`, not the windowed size. Every subsystem that `renderer->Initialize()` creates — the camera's projection matrix, the viewport, the depth-stencil buffer dimensions, the GUI layout coordinates, the FX layer resolution — reads from `winMetrics`. If `winMetrics` still reflects the windowed dimensions at this point, all of those subsystems initialise with the wrong coordinate space and then immediately have it changed out from under them when `SetDisplayMode()` applies exclusive fullscreen. The override prevents this double-init and ensures every subsystem sees the correct final resolution from the moment it is first configured.

`SetFullExclusive()` will later re-confirm these values from the actual confirmed back-buffer dimensions and write them again, but the initial override means the intermediate state is never incorrect.

---

#### 1.5.5 Step 4 — Renderer Initialisation, Then Display Mode, Then Threads

The three calls that set up the renderer and its display mode appear in this strict order:

```cpp
renderer->Initialize(hwnd, hInstance);     // 1. Create device, swap chain, all GPU resources
// ...
renderer->SetDisplayMode();                // 2. Transition to the configured screen mode
// ...
renderer->StartRendererThreads();          // 3. Start render/loader threads
```

**Why `Initialize` before `SetDisplayMode`:** `SetDisplayMode()` calls `SetFullscreenState` (exclusive) or `SetFullScreen()` (borderless), both of which operate on the swap chain and its resources. The swap chain does not exist until `Initialize()` creates it. Calling `SetDisplayMode()` before `Initialize()` would crash immediately — there is no device, no swap chain, no render target view, and no D2D context to transition.

**Why `SetDisplayMode` before `StartRendererThreads`:** The renderer threads (`THREAD_RENDERER` and `THREAD_LOADER`) begin calling `RenderFrame()` the moment they start. For exclusive fullscreen, the display mode transition acquires the render mutex, releases all swap-chain-dependent resources (render target views, depth-stencil views, D2D render targets), re-creates them at the new resolution, and re-establishes the viewport. If the renderer thread is alive and calling `RenderFrame()` concurrently with this tear-down-and-rebuild sequence, it will attempt to use resources that have been `Reset()` mid-frame, causing a null-pointer dereference or a D3D device-removed error. The mode is therefore applied while the renderer is still fully single-threaded.

**Geometry ownership:** `SetDisplayMode` places the window before renderer threads
start. Its transition flag suppresses reentrant `WM_SIZE` work; each backend then
sizes its resources explicitly. Startup must not apply another `SetWindowPos`
afterward: doing so can undo DPI/work-area fitting or change the selected monitor.

**Bordered-window follow-up (2026-11-15, uncompiled):** DX11, DX12, OpenGL and
Vulkan share `PlaceBorderedGameWindow` in `WinSystem.h`. It restores fixed window
decorations, removes topmost placement, calculates the non-client frame at the
window's DPI, fits oversized resolutions and centres within the nearest monitor's
work area. Viewport, camera, GUI and render dimensions use the resulting client
size. `WM_GETMINMAXINFO` locks that actual outer size after the transition.

The source review covered resolution/aspect, DPI, monitor coordinates, GUI/input
dimensions and the existing resource-recreation paths for MSAA and VSync/tearing.
The fullscreen-entry follow-up checks the return value at startup and attempts a
bordered-window recovery on failure, enabling global cursor suppression only after
exclusive entry succeeds. OpenGL guards messages before the display change and
refreshes its camera projection for every mode; OpenGL and Vulkan forward the
explicit refresh-rate argument. Vulkan targets the selected monitor and tests mode
support before destroying its swapchain. Leaving exclusive for borderless first
releases exclusive mode on all four backends. DXGI fullscreen metrics retain the
output's desktop origin, and DX11 refreshes GUI layout after entry. Vulkan releases
the old surface before restoring desktop resolution on exit.

It does not establish that every setting combination works on hardware. Manual
verification is required for each of DX11/DX12/OpenGL/Vulkan in Windowed,
Borderless and Full Screen, with AA off/on and supported sample counts, VSync
off/on, low/native/oversized resolutions, 100/150/200% scaling, a secondary monitor,
and minimise/restore plus Alt-Tab. Check the full image, pointer alignment, GUI
edges, aspect ratio, taskbar/title bar and retained graphics settings. Windowed
and borderless use desktop refresh; exclusive refresh support depends on the
backend and available hardware modes. Static geometry models are in
`Scripts/validate-street-navigation-display.py`; no build or runtime check was run.

---

#### 1.5.6 Step 5 — Cursor Policy by Mode

Cursor handling differs between modes and must be set before `SetDisplayMode()`:

```cpp
if (config.myConfig.displayMode == 2)
    sysUtils.DisableMouseCursor();   // Suppresses the OS cursor globally
renderer->SetDisplayMode();
```

- **Windowed / Borderless:** The OS cursor is visible on the title bar, the taskbar, and outside the client area. Inside the client area, it is hidden by a `WM_SETCURSOR` handler in `WindowProc` that intercepts `HTCLIENT` hits and calls `SetCursor(nullptr)`. This means the OS cursor vanishes inside the game area but is still available for the user to interact with OS chrome outside it.
- **Exclusive Fullscreen:** `sysUtils.DisableMouseCursor()` calls `ShowCursor(FALSE)` globally. In exclusive mode there is no OS chrome visible — the game owns the entire display — so the engine renders its own cursor sprite if needed. The OS cursor must be fully suppressed before the mode transition so it cannot appear during the brief moment when DXGI is reprogramming the display hardware.

Reversing this order (disabling the cursor after `SetDisplayMode`) would allow the OS cursor to be briefly visible during the transition, which is a visible artefact.

---

#### 1.5.7 The Exclusive Fullscreen Sequence — What Actually Happens Inside SetDisplayMode

For exclusive fullscreen, the DXGI mode transition inside `DX11Renderer::SetDisplayMode()` follows the exact sequence mandated by Microsoft's DXGI best-practice guidelines:

**Step 1 — Capture the current desktop mode for restoration on shutdown.**
`EnumDisplaySettings(nullptr, ENUM_CURRENT_SETTINGS, &m_originalDesktopMode)` stores the monitor's current refresh rate, resolution, and colour depth. This is used at shutdown to restore the desktop to its original state when `SetWindowedScreen()` is called.

**Step 2 — Obtain the DXGI output (monitor) containing the window.**
`m_swapChain->GetContainingOutput(&output)` identifies which physical monitor the game window currently sits on. This is not necessarily `output[0]` on multi-monitor systems. The engine falls back to the adapter's first output if `GetContainingOutput` fails (possible early in startup before the swap chain has been associated with an output).

**Step 3 — Find the closest supported display mode.**
`output->FindClosestMatchingMode()` takes the requested resolution and refresh rate and returns the closest mode the monitor actually supports. This prevents a black-screen or mode-switch failure if the user configures a resolution the hardware does not natively expose — DXGI will round to the nearest supported mode. The returned `closestMode` is used for all subsequent steps, not the originally requested dimensions.

**Step 4 — Release all swap-chain-dependent resources.**
Before any mode change, the D2D render target, D2D context, DXGI surface, brush resources, video bitmaps, the 3D render target view, depth-stencil view, and depth-stencil buffer are all released. The D3D immediate context is flushed and `WaitForGPUToFinish()` is called to ensure the GPU command queue is drained. This is mandatory — DXGI will refuse to resize or change the fullscreen state if any COM reference to a swap-chain buffer is still held.

**Step 5 — ResizeTarget with the closest mode (first call).**
`m_swapChain->ResizeTarget(&closestMode)` tells DXGI the intended output resolution before exclusive ownership is acquired. This prevents a black-screen flash that can occur when `SetFullscreenState` internally selects a mode that differs from the swap chain's current size.

**Step 6 — SetFullscreenState(TRUE).**
This is the call that physically programs the display hardware and takes exclusive ownership. After this returns, no other application can write to the monitor. If this call fails, the engine rolls back all flags and returns `false` — it does not retry, because a failed exclusive mode transition leaves the display in an unpredictable state and must be diagnosed rather than silently ignored.

**Step 7 — ResizeTarget again with the refresh rate zeroed.**
Per Microsoft's DXGI programming guide, calling `ResizeTarget` a second time with `RefreshRate.Numerator = 0` suppresses the extra unsolicited `WM_SIZE` and mode-switch that DXGI would otherwise trigger automatically after `SetFullscreenState`. Without this step, some GPU drivers fire an additional display mode change immediately after exclusive fullscreen is entered, causing a second black-screen flash.

**Step 8 — ResizeBuffers to the confirmed exclusive resolution.**
`m_swapChain->ResizeBuffers()` resizes the back buffers to exactly the dimensions confirmed by `FindClosestMatchingMode`. Using `closestMode.Width` and `closestMode.Height` (not the user-requested values) ensures the buffers match the actual hardware mode.

**Step 9 — Recreate all dependent resources.**
The render target view, depth-stencil buffer, viewport, pipeline states, and the complete D2D/DirectWrite layer are recreated at the new dimensions. `winMetrics` is written with the confirmed final dimensions, and the camera's projection matrix is updated via `myCamera.UpdateResolution()`.

The two atomic flags `bFullScreenTransition` and `threadManager.threadVars.bSettingFullScreen` are set to `true` at the start of this sequence and cleared at the end. `WM_SIZE` in `WindowProc` checks `bSettingFullScreen` and returns immediately if it is set, preventing the resize handler from racing with the mode transition sequence.

---

#### 1.5.8 The Borderless Fullscreen Sequence

Borderless fullscreen is mechanically simpler and is the recommended approach for games targeting Windows 10 and 11. `SetDisplayMode` with mode `1` calls `SetFullScreen()` (the internal borderless method), which:

1. Changes the window style to `WS_POPUP` (no title bar, no border, no resize chrome).
2. Calls `SetWindowPos(hwnd, HWND_TOP, 0, 0, monitorWidth, monitorHeight, SWP_FRAMECHANGED)` to expand the window to the full monitor extents.
3. Leaves the DXGI swap chain entirely in windowed mode.

The swap chain never calls `SetFullscreenState` — it remains a windowed swap chain whose client area happens to fill the entire screen. This is advantageous because:

- **Alt+Tab is instant.** Since the display hardware is not reprogrammed, switching away from and back to the application takes milliseconds rather than the 0.5–2 seconds typical of exclusive mode.
- **Multi-monitor setups work correctly.** The window sits on one monitor without affecting the display mode of adjacent monitors.
- **Windows 10/11 automatically enable "fullscreen optimisations"** for borderless windows that fill a monitor, which gives performance characteristics nearly identical to exclusive mode in most scenarios.

The trade-off is that exclusive fullscreen gives the game direct control over the display's refresh rate and colour depth, which can be important for VSync tear-free performance at non-standard refresh rates (e.g. 144 Hz or 240 Hz where Windows' compositing may not honour the rate). For standard 60 Hz operation the difference is negligible.

---

#### 1.5.9 Per-Renderer Considerations

While `SetDisplayMode()` is exposed through the same `renderer->SetDisplayMode()` interface on all four backends, each renderer has backend-specific requirements that the common startup sequence must satisfy:

**DirectX 11:** The DX11 renderer uses the `DXGI_SWAP_CHAIN_FLAG_ALLOW_MODE_SWITCH` flag on the swap chain, which is required for `SetFullscreenState` to be permitted. Without this flag, any attempt to enter exclusive fullscreen returns `DXGI_ERROR_INVALID_CALL`. The flag is set at swap chain creation time inside `Initialize()` — another reason `SetDisplayMode()` must follow `Initialize()`.

**DirectX 12:** DX12's approach uses an `IDXGISwapChain3` with explicit fence-based frame synchronisation. Before any mode change, all outstanding frame fences must be waited on — the GPU must have consumed every queued command before the back buffers can be resized. The `WaitForGPUToFinish()` call inside the DX12 renderer's mode-transition path ensures this. Missing this wait causes a `DXGI_ERROR_WAS_STILL_DRAWING` error when `ResizeBuffers` is called with in-flight frames.

**OpenGL:** OpenGL has no concept of DXGI swap chains or `SetFullscreenState`. Borderless fullscreen is handled identically to the DX path (Win32 window geometry). True exclusive fullscreen with a mode switch uses `ChangeDisplaySettings` / `ChangeDisplaySettingsEx` to reprogram the display hardware directly, then resizes the OpenGL window to cover the new resolution. The WGL rendering context is not destroyed and recreated during this transition — it survives across resolution changes as long as the HWND remains the same.

**Vulkan:** The Vulkan surface (`VkSurfaceKHR`) is created against the `HWND` during `Initialize()`. For borderless, the Win32 window geometry changes identically to the other backends, and the Vulkan swap chain is recreated (`vkCreateSwapchainKHR`) with the new extents. For exclusive fullscreen, Vulkan on Windows can use the `VK_EXT_full_screen_exclusive` extension to take direct display ownership, which bypasses the DXGI layer entirely. The engine's Vulkan path currently uses the same Win32 borderless approach as the other backends for consistency and robustness across driver generations.

---

#### 1.5.10 Why This Code Must Be Changed With Extreme Caution

The startup sequence in `main.cpp` between `ConfigureProcessDpiAwareness()` and `renderer->StartRendererThreads()` is one of the most fragile sections of the entire engine. Every statement is there for a specific reason, proven by past breakage. The following changes will each produce a distinct and often hard-to-diagnose failure:

| Change | Failure |
| --- | --- |
| Move `ConfigureProcessDpiAwareness()` after window creation | Win32 APIs report logical pixels; swap chain / OpenGL / Vulkan surface are at physical pixels. On a 200%-scaled display: window occupies only the top-left quarter of the screen. |
| Remove `DisableProcessWindowsGhosting()` | During exclusive fullscreen transitions, Windows draws a frozen ghost of the windowed window on top of the mode change, producing a visible artefact lasting up to 5 seconds. |
| Create the window with `WS_POPUP` or `WS_OVERLAPPEDWINDOW` instead of `WS_WINDOWED_FIXED` | `AdjustWindowRect` will compute wrong outer dimensions; the client area will not match the configured resolution. On OpenGL, `CS_OWNDC` will not be set correctly and WGL context creation will fail or the DC will not persist. |
| Skip the exclusive fullscreen `winMetrics` override (Step 4 above) | Camera projection matrices, GUI coordinate system, FX layer, and viewport are all initialised at the windowed resolution. `SetDisplayMode` then immediately invalidates them. Subsystems that cache their resolution at init time (GUI layout, some FX effects) will produce incorrect output for the rest of the session. |
| Call `renderer->SetDisplayMode()` before `renderer->Initialize()` | There is no device, no swap chain, and no DXGI output. `SetFullscreenState` and `SetWindowPos` will crash with null pointer dereferences or return `DXGI_ERROR_INVALID_CALL`. |
| Call `renderer->StartRendererThreads()` before `renderer->SetDisplayMode()` | The renderer thread begins calling `RenderFrame()`. When `SetDisplayMode` tears down the render target view and D2D context to recreate them at the fullscreen resolution, the render thread is concurrently using those resources. Result: random device-removed errors, access violations, or visual corruption depending on the timing. |
| Call `renderer->StartRendererThreads()` after `SetWindowPos` for borderless | `SetWindowPos` fires `WM_SIZE` synchronously. `WM_SIZE` calls `Resize()` which calls `Clean2DTextures()`. The loader thread has not started yet and cannot reload the D2D textures. The textures are destroyed and never reloaded, leaving the GUI and 2D overlay permanently blank. |
| Skip `sysUtils.DisableMouseCursor()` for exclusive fullscreen | The OS cursor is visible during the exclusive mode transition. On most systems it remains visible for the entire session because there is no subsequent `ShowCursor(FALSE)` call. |
| Skip the first `ResizeTarget` call inside `SetFullscreenState` | On many AMD and some NVIDIA drivers, `SetFullscreenState(TRUE)` internally selects a mode based on the swap chain's current size rather than the intended exclusive resolution. If these differ, the result is a persistent black screen or a mismatched resolution. |
| Skip the second `ResizeTarget` call (zeroed refresh) | DXGI fires an extra `WM_SIZE` and an additional unsolicited mode switch after `SetFullscreenState` returns. On affected driver/hardware combinations this produces a second black-screen flash and can destabilise the `bIsResizing` flag state. |
| Call `ResizeBuffers` before `WaitForGPUToFinish` (DX12 path) | The GPU may still be reading from back buffers being resized. Result: `DXGI_ERROR_WAS_STILL_DRAWING` or GPU memory corruption with delayed crash. |

The rule for any change to this section of `main.cpp` is: **identify the specific bug or requirement that demands the change, trace every downstream dependency of the statement being moved or modified, and test all three display modes on at least two different GPU vendors (NVIDIA and AMD) before considering the change safe.** Empirically, changes to this sequence that seem harmless in testing on one machine frequently break on another GPU driver or DPI scaling configuration.

[Back to Table of Contents](#table-of-contents)

---

### 1.6 How 2D and 3D Content Coexist

CPGE renders 2D and 3D content in distinct layers each frame, composited together without any render-to-texture round-trip:

1. **3D layer** — All 3D models, lights, and shadows are drawn first, writing to the depth buffer and the colour back buffer via the 3D pipeline (vertex/pixel shaders, constant buffers, texture samplers).

2. **FX layer** — Visual effects (particles, starfields, fade quads, warp tunnels) are drawn on top of the 3D content. Most FX effects use the same 3D device context / command list but draw either as screen-space quads or procedural geometry with no depth writes (so they always appear in front of 3D geometry).

3. **2D / GUI layer** — All GUI windows, buttons, text labels, HUD elements, the developer console, and 2D sprites are drawn last via the Direct2D / DirectWrite overlay. This layer is rendered directly onto the same DXGI swap-chain surface as the 3D content using a shared surface (`IDXGIBackBuffer` → `ID2D1Bitmap` interop on DX11; the 11on12 wrapped resource pattern on DX12 and Vulkan), so there is no expensive copy from a 2D render target to the 3D back buffer — they share the exact same memory.

This layered approach means a developer can mix rich 3D environments, full-screen visual transition effects, and crisp GUI text all in the same frame at 60 fps without any performance compromise.

---

### 1.7 Current Development Status

> **Build v0.0.1682 — June 2026**

| Backend | Rendering | FX | Models | Animation | GUI / 2D |
| --- | --- | --- | --- | --- | --- |
| DirectX 11 | Complete | Complete | Complete | Complete | Complete |
| DirectX 12 | Complete | Complete | Complete | Complete | Complete |
| OpenGL | Active development | Complete | Complete | Complete | Complete |
| Vulkan | Active development | Complete | Complete | Complete | Complete |

DirectX 11 is the **primary battle-tested backend** against which all features are first developed and verified. DirectX 12, OpenGL, and Vulkan are fully implementing parity with the DX11 path as the primary development focus for the current release cycle. All four backends compile and run; feature gaps are tracked and addressed systematically.

[Back to Table of Contents](#table-of-contents)

---

## 2. About the Author

| Field | Detail |
| --- | --- |
| **Name** | Daniel J. Hobson |
| **Location** | Melbourne, Victoria, Australia |
| **Titles** | Systems Analyst · Engine Architect · Software Developer · Business Systems Analyst |
| **Experience** | 35+ Years in Systems Engineering, Analysis, and Software/Systems Design & Development |
| **GitHub** | [https://github.com/LordAries1972/CPGE](https://github.com/LordAries1972/CPGE) |
| **Website** | [https://ultimanium.com/index.php?action=cpge](https://ultimanium.com/index.php?action=cpge) |

---

### 2.1 Professional Background

Daniel J. Hobson is a veteran **Systems Analyst, Engine Architect, and Software Developer** based in Melbourne, Victoria, Australia. With over 35 years of hands-on professional experience, his career has spanned an unusually wide range of computing domains — from large-scale enterprise business systems and embedded hardware interfaces, through to real-time multimedia pipelines, low-level graphics API programming, and full game engine architecture.

He began writing software at a time when programming was a discipline that demanded a thorough understanding of the hardware beneath you. There were no visual editors that abstracted away memory management, no garbage collectors to clean up after poor allocation decisions, and no framework layers that shielded you from the consequences of bad pointer arithmetic. This formative environment produced a developer who thinks in terms of **what the hardware is actually doing** — how data moves through CPU caches, how the GPU command queue drains, how OS scheduling affects real-time loop timing — rather than in terms of what a framework is supposed to do for you.

This background in low-level systems thinking is directly visible throughout CPGE's architecture. Buffer management decisions, threading strategies, constant-buffer layout rules, and the choice to implement audio mixing in software rather than delegating it to a third-party library all reflect an engineer who is most comfortable working as close to the metal as the problem allows.

---

### 2.2 What He Built Before CPGE

Before CPGE, Daniel's professional work included:

- **Enterprise Business Systems** — large-scale business analysis, systems design, and software development for enterprise environments. This background gives CPGE an unusually rigorous approach to data integrity, configuration validation, and fault tolerance that is often absent in purely game-focused engines.

- **Embedded Systems & Hardware Integration** — real-time work with hardware requiring deterministic timing, tight resource budgets, and zero-tolerance failure modes. This is the origin of CPGE's strict performance targets (60 fps is a hard requirement, not a guideline), its minimal-allocation philosophy in hot paths, and its preference for fixed-size buffers over dynamic containers where timing predictability matters.

- **Multimedia Pipeline Development** — extensive work with audio and video processing pipelines, including codec integration, buffer management for streaming media, and real-time mixing. This directly produced CPGE's in-house XM tracker player, its DirectSound SFX manager, and its Windows Media Foundation integration — all built from a deep understanding of how audio data flows from a file on disk to the speaker without artefacts.

- **Cross-Platform Compatibility Analysis** — analysis and design work for systems required to run across multiple operating systems and hardware targets. This is the direct origin of CPGE's platform-abstraction architecture: the conditional-compilation strategy, the `PLATFORM_WINDOWS` / `PLATFORM_LINUX` / `PLATFORM_ANDROID` / `PLATFORM_APPLE` / `PLATFORM_IOS` guards, and the goal of a single codebase that produces correct, efficient binaries for every target.

---

### 2.3 Why He Built CPGE

CPGE was not created to fill a gap in the commercial market — it was created out of genuine passion for the craft of engine programming, a desire to preserve and demonstrate old-school systems programming techniques that are increasingly rare in the modern development landscape, and a strong personal conviction about the cost of games to consumers.

Daniel's driving motivations are:

**Preservation of Low-Level Programming Knowledge**
There is a growing concern in the software industry that the generation of developers entering the workforce today has limited exposure to low-level systems programming. High-level frameworks, visual scripting, and abstraction-heavy engines have made it possible to ship a product without ever understanding what the GPU is doing, why a heap allocation in a render loop is problematic, or how a mutex prevents a race condition. CPGE exists, in part, as a living demonstration that these skills still matter — and as a reference implementation that younger developers can study to learn them.

**Freedom from Commercial Engine Fees**
Major commercial game engines charge royalties or licence fees that pass directly into the cost of the final game — costs that are ultimately borne by the consumer. Daniel believes this cycle is unnecessary and harmful to the gaming community. If a professional-quality engine can be provided free of charge with no royalties, game developers can price their products lower while still making a fair return. CPGE is his practical answer to this: a fully capable engine with zero fees, zero royalties, and a single attribution requirement.

**Full Transparency and Control**
When you build on a third-party engine, you accept that there are parts of the system you cannot inspect, change, or diagnose. When the engine has a bug that affects your game, you wait for the engine vendor's fix. When the engine's performance characteristics do not match your game's needs, you work around them. CPGE removes this entirely — every subsystem is in the source, every decision is documented, and every developer using CPGE has the same complete access to the codebase as the author.

**A Platform for His Own Game**
CPGE is also the engine being used to build Daniel's own upcoming game, **"The Shadows of Orion"** — a 3D flight-based game that will serve as the engine's first full commercial demonstration. This means CPGE is not a theoretical exercise — every subsystem must work well enough to ship a real game on it, which drives a much higher standard of quality and completeness than a pure academic or hobbyist project.

---

### 2.4 His Engineering Principles

The principles that govern how Daniel writes code are not abstract ideals — they are observable throughout the CPGE codebase and have direct, practical consequences for developers who use the engine.

**Own what you ship.** If your product depends on it, you should understand it completely. External libraries are accepted only when the cost of building the equivalent exceeds the benefit by a clear margin (as with the platform store SDKs and the JSON parser). Everything else is built in-house, documented in-house, and debugged in-house.

**Diagnostics are not optional.** A crash with no information is worse than no crash — it destroys developer time. Every subsystem in CPGE emits structured log messages at multiple severity levels. The exception handler produces a human-readable call-stack log with breadcrumb trail on any fault. Shader compilation failures produce a colour-coded fallback rendering so the fault is immediately visible on screen rather than producing a silent black frame. These are not afterthoughts — they are designed-in features of every subsystem.

**Strict standards compliance is not pedantry — it is future-proofing.** Code that relies on undefined behaviour, compiler extensions, or platform-specific assumptions has a limited lifespan. CPGE targets C++17 strictly, and every API call is made against the documented specification for that API. This is why the engine compiles cleanly on multiple compilers and why porting to new platforms is a matter of adding the platform-specific renderer blocks rather than fixing widespread undefined behaviour.

**Performance is a design constraint, not an optimisation pass.** Decisions that would compromise the 60 fps target are rejected at the design stage. Hot paths avoid heap allocation, use lookup tables for expensive math, cache COM objects rather than recreating them per frame, and use atomics rather than mutexes for the lightest synchronisation operations. This approach is rooted in Daniel's embedded systems background, where performance requirements are non-negotiable constraints rather than aspirational targets.

**Readability and comments are mandatory.** The CPGE codebase is heavily commented at every level. Every non-obvious decision has a comment explaining why it was made. Every function that interacts with a platform API has comments referencing the specific API behaviour being relied upon. This is intentional — CPGE is also a learning resource, and code that cannot be understood is code that cannot be learned from.

---

### 2.5 His View on the Gaming Industry

Daniel has strong and plainly-stated views on the modern gaming industry, particularly around pricing and the economics of game engines. These views shaped the licence terms for CPGE and the entire motivation behind making it free.

He believes the era of "gotcha" mobile games, season passes for content that should have been in the base product, and premium engine royalties added to development costs have collectively made gaming unnecessarily expensive for consumers. His position is straightforward: if a professional engine is free to use, developers have lower production costs, and those lower costs can be passed on to players. Lower prices increase the size of the potential market, which benefits everyone in the chain.

CPGE is his direct, practical contribution toward that outcome. It is the engine that he wishes had existed when he started building games — professional, complete, transparent, and entirely free.

---

### 2.6 Current Focus

As of June 2026, Daniel's active work is split between:

- **Engine Development** — bringing DirectX 12, OpenGL, and Vulkan to full feature parity with the DX11 backend; completing the window-resize pipeline across all four backends; and advancing the scene management, FBX import, and animation systems.
- **Game Development** — pre-production design work on *The Shadows of Orion*, the first full game to be built and released on CPGE. This game will serve as the definitive public demonstration of the engine's capabilities.
- **Documentation** — this document and the broader suite of per-subsystem usage guides in the `Docs/` folder, ensuring that developers who want to use CPGE can get up to speed without needing to reverse-engineer the codebase.
- **Community Building** — the CPGE project website at [ultimanium.com](https://ultimanium.com/index.php?action=cpge) provides a forum and project news for contributors and interested developers.

For further background on the project's origins and a more personal statement from the author, see [ABOUT.md](ABOUT.md).

[Back to Table of Contents](#table-of-contents)

---

## 3. Project Philosophy & Design Principles

CPGE's development is governed by a set of non-negotiable engineering principles. These are not aspirational ideals written for a readme — they are **active constraints** that have shaped every subsystem, every API decision, and every architectural trade-off made in the codebase. Understanding them is essential for any developer who wants to extend the engine, contribute to it, or simply understand why it is built the way it is.

---

### 3.1 No Third-Party Wrappers

Every subsystem in CPGE is implemented from scratch, in-house, with no reliance on external libraries beyond the platform SDKs and one MIT-licensed JSON parser. This is a deliberate and carefully considered engineering position, not a reflexive rejection of all external code.

#### Why Third-Party Libraries Are Avoided

Third-party libraries introduce a class of problems that in-house implementations do not:

- **Hidden performance overhead.** Most general-purpose libraries are designed to handle a wide variety of use cases. They allocate memory defensively, copy data conservatively, and optimise for correctness across many scenarios rather than for the specific access patterns of a real-time game loop. When you use a library, you accept whatever allocation strategy it has chosen — and in a 16 ms frame budget, unexpected allocations in hot paths produce frame-time spikes that are extremely difficult to trace.

- **Uncontrollable dependency chains.** A library depends on other libraries, which depend on others. Each link in this chain is a potential source of breaking changes, licence renegotiations, or abandonment. CPGE has no dependency chain beyond the OS platform SDKs, which are stable by definition.

- **Black-box debugging.** When something goes wrong inside a third-party library, you are looking at a call stack that passes through code you cannot read, cannot modify, and may not even have debug symbols for. Every hour spent debugging a third-party library failure is an hour that could have been spent fixing the problem. CPGE's in-house subsystems are fully transparent — every function is readable, every decision is commented, and every failure path emits a diagnostic message.

- **Licence incompatibility risk.** Libraries change licences. What is permissive today may acquire a commercial requirement in the next major version. CPGE's zero-dependency policy eliminates this risk entirely for the engine core.

#### What Is Permitted

The principle is not absolute — it is applied with engineering judgement:

- **`nlohmann/json`** — The JSON parser by Niels Lohmann ([https://github.com/nlohmann/json](https://github.com/nlohmann/json)) is used for reading and writing `GameConfig.cfg`. The cost of building a correct, robust JSON parser from scratch is very high (JSON has many edge cases), the library is header-only and MIT-licensed (no build dependency, no licence risk), and configuration I/O is not a performance-critical path. This is a justified exception.

- **Platform Store SDKs** (Steam `steam_api.lib`, Google Play services, iOS App Store frameworks) — These are mandatory for distribution on their respective platforms. There is no in-house alternative. They are included in the repository (in the `steam/` folder for the Steam SDK) but are **excluded from all builds** until a commercial release is actively prepared. No game-logic code may call into these SDKs without explicit authorisation.

- **Vulkan SDK / shaderc** — The Vulkan SDK itself is a mandatory platform SDK for Vulkan development, analogous to the DirectX SDK. `libshaderc` (the runtime GLSL compiler within the Vulkan SDK) is used optionally for the FX manager's fullscreen quad shader — the engine degrades gracefully if shaderc is not present.

#### What This Means for Developers

When extending CPGE, the in-house rule applies to your contributions as well. If you need a new capability — a compression algorithm, a path-finding routine, a new file format parser — the expectation is that you implement it in C++ within the engine. If you believe a library exception is justified, document the case clearly (licence, performance analysis, cost-to-build estimate) and raise it for review on the project's GitHub.

---

### 3.2 Strict Conditional Compilation

CPGE supports four graphics backends in a single source tree. The mechanism that makes this feasible without performance penalty is **preprocessor-guarded conditional compilation** — one of the central structural decisions of the entire codebase.

#### How It Works

At build time, exactly one renderer token is defined for the entire compilation unit:

| Token | Meaning |
| --- | --- |
| `__USE_DIRECTX_11__` | Compile the DirectX 11 backend |
| `__USE_DIRECTX_12__` | Compile the DirectX 12 backend |
| `__USE_OPENGL__` | Compile the OpenGL backend |
| `__USE_VULKAN__` | Compile the Vulkan backend |

This token is injected by `cmake-build.bat` via CMake's `add_compile_definitions()` call. Every source file in the engine receives exactly one of these defines at compile time, and only one.

The master include file, [`Includes.h`](../Includes.h), uses this token to select which SDK headers to include and which libraries to link. For example, `__USE_DIRECTX_11__` causes `<d3d11.h>`, `<d3dcompiler.h>`, `<xaudio2.h>`, `<dsound.h>`, `<d2d1_1.h>`, and `<dwrite.h>` to be included, and links `d3d11.lib`, `dxgi.lib`, `xaudio2.lib`, `dsound.lib`, `d2d1.lib`, and `dwrite.lib`. None of the Vulkan, OpenGL, or DX12 headers or libraries are present in the DX11 binary at all.

#### Guards Throughout the Codebase

The guards propagate through every file that has renderer-specific behaviour. For example, a shared file like `Models.cpp` that handles model loading for all backends uses blocks such as:

```cpp
#if defined(__USE_DIRECTX_11__)
    // DX11-specific buffer creation via ID3D11Device
#elif defined(__USE_DIRECTX_12__)
    // DX12-specific upload heap / default heap copy
#elif defined(__USE_OPENGL__)
    // OpenGL VAO / VBO / EBO creation
#elif defined(__USE_VULKAN__)
    // Vulkan VkBuffer + VkDeviceMemory allocation
#endif
```

This means that when you are reading the DX11 binary's assembly output, there is genuinely no Vulkan or OpenGL code present — not dead code, not disabled code paths, but code that was never compiled into that translation unit.

#### Why Not Runtime Selection?

A common alternative is to use a `Renderer` abstract base class with virtual methods, and select the backend at startup based on configuration. CPGE does have a `Renderer` base class and `RendererFactory` for startup selection — but the heavy-cost work (buffer creation, shader compilation, resource binding) is not virtualised in hot paths.

Virtual dispatch in a render loop adds indirect call overhead on every draw call. More significantly, with runtime selection, **all backends must be present in the binary** — all their headers, all their data structures, all their memory layouts. This increases binary size, link time, and the number of SDK dependencies that every platform must have installed. It also means a bug in the Vulkan path could theoretically affect DX11 users through shared state, even if the Vulkan code path is never reached at runtime.

Conditional compilation eliminates all of this. The DX11 binary has no Vulkan code, no Vulkan headers, no Vulkan state, and no Vulkan bugs.

#### Guard Rules for Contributors

Every source file that calls a renderer-specific API **must** wrap that call in the correct `#if defined(...)` guard. This applies equally to new code added to existing shared files and to new source files added to the project. The build system enforces this — a shared file with an unguarded `ID3D11Device*` field will fail to compile on the OpenGL build with a clear error, surfacing the missing guard immediately.

The `logLevelMessage` function always takes exactly **two arguments** (a `LogLevel` and a `const wchar_t*` message) across all backends — this is a fixed interface that must not be altered.

---

### 3.3 Thread Safety by Design

CPGE runs multiple concurrent execution threads simultaneously during normal operation. Thread safety is not an afterthought applied to subsystems after they are written — it is designed in from the start, with each subsystem knowing exactly which thread it owns, which threads may call into it, and what protection is required for each shared resource.

#### The Named Thread Model

Every thread in CPGE is registered with the `ThreadManager` by a logical name from the `ThreadNameID` enum. This replaces raw OS thread IDs with meaningful identifiers that appear in log output, status queries, and shutdown sequencing:

| Thread Name | Owner Subsystem | Responsibility |
| --- | --- | --- |
| `THREAD_RENDERER` | Renderer | The primary render loop — draws frames and calls Present() |
| `THREAD_LOADER` | IOLoaderThread | Loads assets from disk, uploads to GPU, signals completion |
| `THREAD_AUDIO` | SoundManager / XMMODPlayer | Mixes audio channels and fills DirectSound buffers |
| `THREAD_NETWORK` | NetworkManager | Receives and sends network packets |
| `THREAD_AI` | GamingAI | Runs the player behaviour analysis pass |
| `THREAD_FILEIO` | FileIO | Drains the file I/O priority queue |

No two threads in this table own the same data. Data that must cross thread boundaries does so through one of three mechanisms:

1. **Atomic flags** (`std::atomic<bool>`, `std::atomic<int>`) — for simple state signals (e.g., `bLoadComplete`, `bIsRendering`, `bIsResizing`). Atomics are used when the shared value is a single word and only needs to be read or written, not compared-and-swapped on complex state.

2. **Mutex-protected critical sections** — for shared collections or multi-field structures that must be read or written atomically as a unit (e.g., the effects queue in `FXManager`, the model list in `SceneManager`). Mutexes are always named, always created through `ThreadManager`, and always acquired through `ThreadLockHelper`.

3. **Cross-thread command queues** — for operations that must execute on a specific thread (e.g., GPU buffer uploads must happen on the render thread's command list). The loader thread places the command in a queue; the render thread drains it at the start of the next frame.

#### ThreadLockHelper — RAII Lock Management

The `ThreadLockHelper` class is a RAII (Resource Acquisition Is Initialization) wrapper around a named mutex. Its purpose is to guarantee that a locked mutex is **always** released — even if the protected code block throws an exception, returns early, or is abandoned due to a logic error.

```cpp
// Correct usage — lock is acquired on construction:
{
    ThreadLockHelper lock(threadManager.GetLock("FXManager"));
    // Safe to read/write fxManager.effects here.
}
// Lock is automatically released here, whether we reach this
// line normally or via an exception unwinding the stack.
```

Without RAII guards, a missed unlock in an error path leaves the mutex permanently locked, causing the next thread to attempt acquisition to deadlock indefinitely — a fault that is extremely difficult to reproduce and diagnose. `ThreadLockHelper` makes this class of bug impossible.

`ThreadLockHelper` also supports:

- **Timeout-based acquisition** — if a lock cannot be acquired within a configurable timeout period, it logs a warning rather than blocking indefinitely, making potential deadlocks detectable in Debug builds.
- **Multiple-lock acquisition** — when a function must hold two or more locks simultaneously, `ThreadLockHelper` enforces a consistent acquisition order to prevent the classic A→B / B→A deadlock pattern.

#### The bIsRendering Drain Pattern

A specific thread-safety pattern used throughout CPGE is the `bIsRendering` atomic drain. Before any operation that would mutate GPU-visible resources that are currently in use by the render thread (e.g., removing an effect from the FX queue, destroying a model's vertex buffer, resizing the swap chain), the mutating thread must wait for `bIsRendering` to reach `false`.

```cpp
// Render thread sets this true at frame start, false at frame end.
// Mutating thread waits before touching GPU resources:
while (renderer->bIsRendering.load()) { /* spin or sleep */ }
// Now safe to release or modify the resource.
```

This guarantees the GPU is not mid-draw on the resource being released, preventing use-after-free crashes on GPU-side data.

---

### 3.4 60 fps Performance Target

**60 frames per second is a hard engineering requirement for every CPGE rendering backend**, not a guideline or a best-effort target. This means every design decision — from constant buffer layout to thread synchronisation strategy — must be evaluated against its frame-time impact.

A frame at 60 fps has a budget of approximately **16.67 milliseconds** from the start of the render call to the call to `Present()`. The engine must complete the following within that window:

- Input polling (keyboard, joystick).
- Per-frame script rule evaluation.
- Physics and AI state updates.
- FX effect advancement.
- Full 3D scene draw (model transforms, lighting, shadows).
- FX layer draw (particles, fades, starfields).
- 2D GUI and text draw via Direct2D.
- Swap chain `Present()`.

Every millisecond spent on one item is a millisecond unavailable to the others. The following specific techniques are applied across the engine to stay within budget:

#### Pre-Computed Lookup Tables

The `MathPrecalculation` system pre-computes sine, cosine, tangent, and their inverses at startup and stores them in fixed-size arrays. Every subsystem that needs trigonometric values in a per-frame loop (the physics update, the particle system, the FX warp tunnel, the camera arc calculation) uses the `FAST_SIN` / `FAST_COS` / `FAST_TAN` macros to retrieve pre-computed results rather than calling the CPU's floating-point sine/cosine instructions. This is particularly impactful in particle systems where hundreds of angle calculations happen per frame.

#### Zero Heap Allocation in Hot Paths

The render loop, the audio mixing callback, and the physics update loop do not allocate from the heap. All buffers, collections, and working memory used in these paths are pre-allocated at startup and reused each frame. The reason is that heap allocation (`new` / `malloc`) calls into the OS allocator, which may block on a lock shared with other threads. In a real-time loop this produces non-deterministic frame-time spikes — frames that usually cost 14 ms occasionally spike to 20 ms or more when the allocator contends.

Where dynamic-size collections are unavoidable (e.g., the FX effects queue), they use `std::vector` with `reserve()` called at startup to pre-allocate capacity, preventing reallocation during normal operation.

#### Cached COM Objects

On Windows, Direct2D and DirectWrite COM objects (text formats, solid-colour brushes, text layouts) are expensive to create — each creation involves heap allocation, reference counting, and in some cases round-trips to the GPU driver. CPGE caches these objects in `std::unordered_map<key, ComPtr<T>>` structures keyed by their parameters (font name, font size, weight, colour). A `GetOrCreateTextFormat()` pattern is used throughout all four renderer backends:

```cpp
// On first call with these params, the format is created and cached.
// On all subsequent calls, the cached pointer is returned immediately.
IDWriteTextFormat* fmt = GetOrCreateTextFormat(L"Arial", 14.0f, DWRITE_FONT_WEIGHT_NORMAL);
```

This eliminates the single largest source of per-frame COM allocation that was historically producing frame spikes and clean-exit crashes (where the allocator detected a COM object still being used on a thread that had been destroyed).

#### Atomic vs. Mutex Selection

The choice between a `std::atomic` and a `std::mutex` has a direct frame-time impact. An atomic load or store is a single CPU instruction on x86 (`MFENCE` / `LOCK XCHG`). A mutex acquisition involves a kernel transition if the mutex is contended, which can cost hundreds of microseconds.

CPGE uses atomics for all simple boolean and integer state that crosses thread boundaries (completion flags, resize flags, rendering flags), and reserves mutexes for multi-field data structures that require exclusive access during a sequence of operations.

#### Delta-Time Capping

The engine computes a per-frame `deltaTime` using `std::chrono::high_resolution_clock`. However, an uncapped delta time is dangerous — if the application is suspended by the OS, minimised, or experiences a one-time spike (e.g., the OS paging in a large asset), the next frame's delta time could be several seconds. This would cause physics objects to teleport, animations to skip, and audio sync to break.

CPGE caps the delta time to a configurable maximum (typically 100 ms — 6 frames) before passing it to physics, animation, and FX update calls. This means a system hiccup causes a momentary slowdown rather than a physics explosion.

#### DX12 Fence Strategy

DirectX 12 requires explicit CPU/GPU synchronisation via fences. An incorrectly implemented fence strategy can stall the CPU waiting for the GPU to finish the previous frame before recording the next one — effectively halving throughput. CPGE uses a **double-buffered command allocator** pattern: two command allocators are maintained, one for the frame currently being recorded by the CPU and one for the frame currently being processed by the GPU. The CPU only waits on the fence when both frames are in flight and it needs to reuse the older allocator — at 60 fps this wait is typically zero because the GPU has finished the previous frame by the time the CPU needs it again.

---

### 3.5 Debug-Centric Construction

A game engine that is difficult to diagnose is a game engine that is difficult to use. CPGE treats diagnostics as a first-class feature — not as logging sprinkled in as an afterthought, but as a structured, multi-level system that is deeply integrated with every subsystem.

#### The Debug Logging System

The `Debug` class provides a structured message logging interface used by every subsystem in the engine. Messages are emitted with an explicit severity level:

| Level | Macro / Constant | Meaning |
| --- | --- | --- |
| `LOG_INFO` | Informational | Normal operational status messages (scene loaded, thread started, audio playing). |
| `LOG_WARNING` | Warning | Unexpected but recoverable situations (texture not found — using fallback, lock timeout exceeded). |
| `LOG_ERROR` | Error | A subsystem operation failed but the engine can continue (vertex buffer creation failed, file not found). |
| `LOG_CRITICAL` | Critical | A fatal error — the engine cannot continue safely (renderer device lost, out of memory). |

All messages are written simultaneously to:

- The **in-game developer console** (see [Section 32](#32-console-window)), appearing in real time as the game runs.
- A **log file** on disk, persisting through crashes and across sessions.
- **Visual Studio's Output window** via `OutputDebugStringW` in `_DEBUG` builds, so log messages appear inline with the debugger.

The log includes a timestamp, the thread ID that emitted the message, and the severity level prefix, making it straightforward to correlate log entries with what was happening in which thread at the time.

#### The ExceptionHandler — Crash Reporting

The `ExceptionHandler` class installs low-level OS exception hooks at startup that catch **both C++ exceptions and platform-level hardware faults** (access violations, divide-by-zero, illegal instruction, stack overflow):

- **Windows** — `SetUnhandledExceptionFilter` (SEH — Structured Exception Handling) catches hardware faults and unhandled Win32 exceptions. `std::set_terminate` catches C++ exceptions that propagate out of `main`. Together they ensure no crash goes unlogged.
- **Linux / macOS** — `sigaction` handlers for `SIGSEGV`, `SIGBUS`, `SIGFPE`, `SIGILL`, and `SIGABRT`.
- **Android** — NDK signal handlers with `/proc/self/maps` for backtrace address resolution.

On any unhandled fault, the handler writes `Except-CallStack.log` to the process working directory. The log contains:

```text
=== CPGE Exception Report ===
Exception Type  : Access Violation (0xC0000005)
Fault Address   : 0x00007FF6A3B21F44
Process ID      : 14832
Thread ID       : 9216
Platform        : Windows 11 x64
Timestamp       : 2026-06-14 15:42:31

=== Call Stack (25 frames) ===
[00] CPGE!Models::SetupModelForRendering+0x1A4  (Models.cpp:847)
[01] CPGE!SceneManager::LoadScene+0x3C8          (SceneManager.cpp:412)
...

=== Breadcrumb Trail ===
-> SceneManager::LoadScene
-> Models::SetupModelForRendering
```

The **breadcrumb trail** is built from `RECORD_FUNCTION_CALL()` macros placed in high-level functions throughout the engine. Each call records the function name to a ring buffer. When a crash occurs, the ring buffer's contents are dumped — providing the sequence of high-level function entries that led to the fault, even if the exact faulting instruction is deep inside a system library with no symbols.

This is a `_DEBUG`-only feature. In Release builds, the handler is disabled and no log is written, keeping Release executables clean of diagnostic overhead.

#### Colour-Coded Shader Fallbacks

When a shader fails to compile or link at runtime (due to a syntax error, a missing constant buffer, or an API incompatibility), rather than producing a black screen or silent incorrect rendering, CPGE substitutes a **fallback shader** that renders affected objects in a distinctive bright colour (typically magenta or solid red). This makes shader failures immediately visible on screen without needing to examine log files — the developer can see at a glance which objects are affected and which are rendering correctly.

The specific error message from the shader compiler is simultaneously written to the Debug log at `LOG_ERROR` severity, providing the exact line number, column, and description of the compilation failure.

#### Per-Frame Diagnostic Overlay

When `showDebugInfo` is set to `true` in `GameConfig.cfg`, the engine renders a per-frame diagnostic overlay on screen using the Direct2D text layer. The overlay displays:

- **Engine name and version** — `CPGE Windows DirectX 11 v0.0.1682`
- **Frame time** — current frame delta time in milliseconds.
- **Frames per second** — derived from the rolling average delta time.
- **Active scene** — the name of the currently loaded scene.
- **Thread status** — whether the loader thread is active, idle, or waiting.

This overlay requires no debugger, no external profiling tool, and no build configuration change — it is always available in any build where `showDebugInfo = true` in the configuration file.

---

### 3.6 C++17 as the Language Standard

CPGE is written strictly to **C++17** and relies on features from that standard throughout the codebase. The choice of C++17 (rather than C++14, C++20, or C++23) reflects the balance between feature availability, compiler support across all target platforms, and the stability of the standard.

#### C++17 Features Used in CPGE

- **`std::filesystem`** — used by the asset loader, file I/O system, and configuration manager for all path manipulation, file existence checks, and directory operations. Eliminates platform-specific `FindFirstFile` / `opendir` code.
- **`std::optional`** — used in subsystem APIs that may or may not return a result (e.g., finding a named model in the scene, looking up a cached text format).
- **`std::string_view`** — used in hot-path string comparisons and log message formatting to avoid heap allocation for temporary string slices.
- **`if constexpr`** — used in template utility functions to select between code paths at compile time without generating dead code.
- **`std::atomic`** and the C++17 memory model — used throughout for all inter-thread flag communications. The C++17 memory model guarantees the specific ordering semantics (acquire/release) that CPGE's `bIsRendering` drain and `bLoadComplete` signal patterns rely on.
- **Structured bindings (`auto [key, value] = ...`)** — used in range-for loops over `std::unordered_map` entries throughout the caching and registry systems.
- **Inline variables** — used for the asset file tables defined in `Includes.h` (`inline const std::wstring texFilename[]`, `inline const std::filesystem::path xmFilePlaylist[]`) so they can be defined in a header without multiple-definition linker errors across translation units.
- **`std::variant`** and **`std::any`** — available but used sparingly; CPGE prefers explicit tagged unions and typed subsystem interfaces over `std::any` for performance predictability.

#### Why Not C++20 or Later?

C++20 introduces modules, coroutines, concepts, and ranges — features that are compelling but whose compiler support across all of CPGE's target platforms (particularly Android NDK and older Linux toolchains) was not sufficiently mature at the time the language baseline was set. C++17 has full, stable support on MSVC (Visual Studio 2022), GCC 7+, and Clang 5+, which covers every platform CPGE targets. The standard will be revisited as target-platform compiler support matures.

---

### 3.7 Free and Open Source

CPGE is released as **free-to-use** for both personal and commercial purposes under a single, lightweight attribution requirement. The full licence terms are in [Section 39](#39-licensing).

#### What Free-to-Use Means in Practice

- You may use CPGE to build any game or application, for any purpose, without paying any fee, royalty, or subscription.
- You may modify the engine source code to suit your needs.
- You may ship a product built on CPGE to end users (free or commercial) without any per-unit fee.
- You must credit CPGE in your product — the preferred method is displaying the CPGE startup screen; at minimum, a credit in your game's about or credits screen is required.

#### Why This Matters

Commercial game engines typically charge either a perpetual licence fee (paid upfront regardless of whether your game ships) or a royalty on gross revenue above a threshold. Both models add to the developer's cost of production, which then flows through to the consumer as a higher game price. CPGE removes this cost entirely.

The attribution requirement exists not as a commercial condition but as a community one — CPGE is being built in public, for free, and the only thing asked in return is that users acknowledge where the engine came from. This sustains the project's visibility, attracts contributors, and builds the community that will continue improving the engine for everyone.

[Back to Table of Contents](#table-of-contents)

---

## 4. Platform & Operating System Support

CPGE is designed from the ground up to target all major operating systems and graphics APIs through a single, unified C++ codebase. Platform support does not mean shipping a different engine per platform — it means the same source compiles correctly and runs correctly on each target, with platform-specific code isolated behind well-defined preprocessor guards.

---

### 4.1 Platform Overview

| Platform | Supported Renderers | API Surface Available | Status |
| --- | --- | --- | --- |
| **Windows 10 / 11** | DirectX 11, DirectX 12, OpenGL, Vulkan | Full Win32, DirectX, Direct2D, DirectWrite, WIC, Media Foundation, WinSock2, DirectSound, XAudio2 | **Primary — all four backends compiling and running** |
| **Linux (Desktop)** | OpenGL, Vulkan | X11/Wayland, Mesa OpenGL, LunarG Vulkan SDK, ALSA/PulseAudio | Planned — platform defines in place, window and audio backends to be wired |
| **Android** | OpenGL ES, Vulkan | Android NDK, EGL, OpenGL ES 3.x, Vulkan (Android extensions) | Planned — platform defines in place |
| **macOS** | OpenGL | Cocoa, OpenGL (deprecated but present), Core Audio | Planned — platform defines in place |
| **iOS** | OpenGL ES | UIKit, OpenGL ES 3.x, Core Audio | Planned — platform defines in place |

> **Note on platform completion:** Windows is the primary development and testing platform. Every non-Windows platform has its `PLATFORM_*` preprocessor define in place and its rendering API tokens selected in `Includes.h`, but the full set of platform-specific subsystem backends (audio, windowing, input, file I/O) is not yet wired for each target. These will be completed as development progresses to each platform — the architecture is deliberately structured so that adding a platform backend is a matter of filling in platform-specific blocks without restructuring any existing code.

---

### 4.2 How Platform Detection Works

Platform detection is performed entirely through **standard C/C++ predefined compiler macros** — macros that all compliant C++ compilers define automatically based on the compilation target. CPGE does not use any custom detection scripts or CMake platform variables for this purpose. The detection logic lives entirely in [`Includes.h`](../Includes.h) and executes at compile time:

```cpp
#if defined(_WIN64) || defined(_WIN32)
    #define PLATFORM_WINDOWS
#elif defined(__linux__)
    #define PLATFORM_LINUX
#elif defined(__ANDROID__)
    #define PLATFORM_ANDROID
#elif defined(__APPLE__)
    #define PLATFORM_APPLE      // macOS
#elif defined(TARGET_OS_IPHONE) || defined(TARGET_IPHONE_SIMULATOR)
    #define PLATFORM_IOS
#endif
```

The `PLATFORM_*` token defined here propagates through every source file in the engine as a single, authoritative identifier for the current compilation target. All platform-specific code in subsystems outside `Includes.h` uses only the `PLATFORM_*` tokens — never the raw compiler macros — so if a new platform's detection macro changes or a new platform is added, the change is made in one place only.

#### Compile-Time Platform Identity Strings

`Includes.h` also defines wide-string identity tokens that the engine uses in version overlays and log output:

```cpp
#if defined(PLATFORM_WINDOWS)
    #define PLATFORM_NAME_W L"Windows"
#elif defined(PLATFORM_LINUX)
    #define PLATFORM_NAME_W L"Linux"
#elif defined(PLATFORM_ANDROID)
    #define PLATFORM_NAME_W L"Android"
#elif defined(PLATFORM_APPLE)
    #define PLATFORM_NAME_W L"macOS"
#elif defined(PLATFORM_IOS)
    #define PLATFORM_NAME_W L"iOS"
#endif
```

These combine with `GAME_NAME_W` and `RENDERER_NAME_W` to form the per-frame overlay string: for example, `CPGE Windows DirectX 11 v0.0.1682`.

---

### 4.3 Windows 10 / 11 — Primary Platform

Windows is CPGE's primary development and testing platform. All four rendering backends (DirectX 11, DirectX 12, OpenGL, and Vulkan) are implemented, compiling, and actively maintained for Windows.

#### Why Windows Is Primary

Windows provides the richest graphics API surface of any consumer desktop platform. The DirectX family (Direct3D 11, Direct3D 12, DXGI, Direct2D, DirectWrite, WIC) is available only on Windows, making it uniquely suited as the platform where the widest range of renderer backends can be tested and compared side by side. The Vulkan SDK (LunarG) and OpenGL (via GLEW) are also first-class on Windows, giving CPGE a single platform on which all four backends can be validated before porting begins.

#### Windows API Surface Used by CPGE

The following Windows APIs are actively used by the engine on the Windows platform:

| API / Library | Purpose | Renderer |
| --- | --- | --- |
| **Direct3D 11** (`d3d11.lib`) | 3D rendering device and command context | DX11 |
| **Direct3D 12** (`d3d12.lib`) | Explicit 3D rendering with command queues | DX12 |
| **DXGI 1.2 / 1.6** (`dxgi.lib`) | Swap chain, display mode enumeration, adapter selection | DX11, DX12 |
| **D3D Shader Compiler** (`d3dcompiler.lib`) | Runtime HLSL shader compilation | DX11, DX12 |
| **Direct2D 1.1 / 1.3** (`d2d1.lib`) | 2D vector rendering, GUI and text overlay | All backends |
| **DirectWrite** (`dwrite.lib`) | High-quality font layout and text rendering | All backends |
| **WIC** (`windowscodecs`) | PNG/JPEG texture decoding for loading | All backends |
| **DirectX 11-on-12** (`d3d11on12.h`) | D2D/DWrite overlay layer for DX12 | DX12 |
| **OpenGL 4.x via GLEW** (`glew32s.lib`, `opengl32.lib`) | 3D rendering | OpenGL |
| **Vulkan 1.x** (`vulkan-1.lib`) | 3D rendering with explicit GPU control | Vulkan |
| **XAudio2** (`xaudio2.lib`) | Audio device interface (used by XMMODPlayer) | DX11 |
| **DirectSound** (`dsound.lib`) | SFX buffer playback (used by SoundManager) | DX11, DX12 |
| **Media Foundation** (`mfapi.lib`, `mfreadwrite.lib`) | MP3/M4A streaming, MP4 video decode | All backends |
| **WASAPI** (via Media Foundation) | System audio loopback for ScreenRecorder | All backends |
| **WinSock2** (`ws2_32.lib`) | TCP/UDP network sockets | All (if networking enabled) |
| **IP Helper API** (`iphlpapi.lib`) | Network interface enumeration | All (if networking enabled) |
| **Speech API (SAPI)** | Text-to-speech output | All |
| **Win32 window management** (`user32.lib`, `gdi32.lib`) | Window creation, message loop, WM_* events | All backends |
| **DbgHelp** (`dbghelp.lib`) | Call-stack symbol resolution for crash logs | Debug builds |

#### Minimum Windows Version

CPGE targets **Windows 10 (version 1903 or later)** as the minimum. This minimum is dictated by:

- Direct3D 12 requiring Windows 10 (it is not available on Windows 8.1 or earlier).
- `std::filesystem` requiring a runtime that ships with Windows 10 1903+ for full path-operation support.
- Media Foundation's H.264 hardware decoder being reliably available from Windows 10 onward.

Windows 11 is fully supported and is the recommended development platform, as it includes the latest DXGI 1.6 features, up-to-date Vulkan ICD (Installable Client Driver) support from GPU vendors, and DirectX Agility SDK support for the latest DX12 features.

#### Windows Build Process

See [Section 5](#5-build-system--compilation) for the full build procedure. In summary: install Visual Studio 2022 with the Desktop C++ workload, run `cmake-build.bat <Renderer> <Config>`, and the corresponding executable is produced in `build\<Renderer>\<Config>\`.

---

### 4.4 Linux (Desktop) — Planned

Linux support targets **mainstream x86-64 desktop distributions** — Ubuntu 22.04 LTS and later, Fedora 38+, Debian 12+, and any distribution shipping GCC 7+ or Clang 5+ with a current Mesa or vendor GPU driver.

#### Planned Renderers on Linux

| Renderer | API | Notes |
| --- | --- | --- |
| **OpenGL** | OpenGL 4.x via Mesa or vendor driver | Mature, well-supported on all Linux GPU drivers |
| **Vulkan** | Vulkan 1.x via LunarG SDK or Mesa-Vulkan | Available on AMD (RADV), NVIDIA (proprietary), Intel (ANV) |

DirectX is not available on Linux natively. The DirectX 11 and 12 backends will not be ported to Linux — OpenGL and Vulkan cover the Linux platform fully.

#### What Needs to Be Wired for Linux

The following subsystem components need Linux-specific implementations before the Linux build is production-ready:

- **Windowing** — replace Win32 window creation (`CreateWindowEx`, `WM_*` message loop) with X11 (`XOpenDisplay`, `XCreateWindow`) or Wayland (`wl_display_connect`, `wl_surface_create`). GLFW (already a dependency for OpenGL on Windows) provides a cross-platform window abstraction that will handle this for the OpenGL build. The Vulkan build will use `VK_KHR_xcb_surface` or `VK_KHR_wayland_surface`.
- **Audio** — replace DirectSound and XAudio2 with ALSA (low-level, for embedded-style targets) or PulseAudio (for desktop Linux). The SoundManager's WAV buffer filling logic is platform-independent; only the output device interface needs replacing.
- **Input** — replace `GetAsyncKeyState` / `WM_KEYDOWN` with X11 `XQueryKeymap` / `XNextEvent`. The `KeyboardHandler` already has platform-specific blocks stubbed.
- **File paths** — `std::filesystem` is platform-independent; the `./Assets/` relative path convention will work on Linux without changes.
- **TTS** — replace the Windows SAPI COM calls with a Linux TTS engine such as eSpeak or Festival.

#### Linux CMakeLists.txt

A `Linux/CMakeLists.txt` is already present in the repository, providing the starting point for Linux build configuration. The renderer selection mechanism, source file list, and shader pipeline are structurally identical to the Windows version.

---

### 4.5 Android — Planned

Android support targets **API level 21 (Android 5.0 Lollipop) or later** on ARM64 hardware, using the Android NDK (Native Development Kit) for C++ compilation.

#### Planned Renderers on Android

| Renderer | API | Notes |
| --- | --- | --- |
| **OpenGL ES 3.x** | via EGL (Embedded-system Graphics Library) | Supported on all Android devices with API 21+ |
| **Vulkan** | Vulkan 1.0+ via Android Vulkan extensions | Available on Android API 24+ with Vulkan-capable GPU |

#### Android-Specific Considerations

- **EGL for OpenGL ES** — on Android, OpenGL ES contexts are created through EGL rather than WGL (Windows) or GLX (Linux). EGL initialises the display (`eglGetDisplay`), creates a window surface (`eglCreateWindowSurface`), and binds the context (`eglMakeCurrent`). The OpenGL renderer's window-management block will be wrapped in `#if defined(PLATFORM_ANDROID)` guards to swap in EGL calls.
- **Android Activity lifecycle** — the Android NDK's `ANativeActivity` interface maps Android lifecycle events (`onStart`, `onStop`, `onResume`, `onPause`, `onWindowFocusChanged`, `onInputQueueCreated`) to the engine's own lifecycle signals. The render loop must handle `onPause` (suspend rendering, release EGL context) and `onResume` (recreate EGL context, reload GPU resources) correctly.
- **Vulkan extensions on Android** — the Vulkan surface extension for Android is `VK_KHR_android_surface`. The Vulkan renderer's instance creation will add this extension when `PLATFORM_ANDROID` is defined.
- **Audio on Android** — the SoundManager and XMMODPlayer will use Android's **AAudio** (API 26+) or **OpenSL ES** (API 21+) as the audio output backend instead of DirectSound/XAudio2.
- **File access on Android** — the Android asset manager (`AAssetManager`) must be used for files packaged in the APK. Files in the app's internal storage (`/data/data/<package>/`) can be accessed via normal `std::filesystem` calls after the path is resolved.
- **Crash logging** — `ExceptionHandler` on Android uses NDK signal handlers and resolves stack frames via `/proc/self/maps`, writing the crash log to `/data/local/tmp/Except-CallStack.log`.

---

### 4.6 macOS — Planned

macOS support targets **macOS 12 Monterey or later** on Apple Silicon (ARM64) and Intel x86-64 hardware.

#### Planned Renderer on macOS

| Renderer | API | Notes |
| --- | --- | --- |
| **OpenGL** | OpenGL 4.1 (Apple's maximum supported version) | Available via the Cocoa `NSOpenGLView` or GLFW |

> **Note on Metal:** Apple deprecated OpenGL on macOS in 2018 and recommends Metal as the native graphics API. However, CPGE's current scope does not include a Metal backend — the OpenGL path covers macOS sufficiently for the development target games. A Metal backend may be added in a future release if macOS becomes a primary distribution target.

#### macOS-Specific Considerations

- **Maximum OpenGL version** — Apple's OpenGL implementation is capped at **OpenGL 4.1** and does not support all OpenGL 4.x extensions available on Windows/Linux. CPGE's OpenGL renderer must be careful not to rely on functionality above 4.1 in code paths that will run on macOS.
- **Cocoa window creation** — macOS applications use the Cocoa framework (`NSApplication`, `NSWindow`, `NSOpenGLView`) for windowing and event handling. GLFW abstracts this and is the recommended window management layer for the macOS build.
- **Audio on macOS** — DirectSound and XAudio2 are not available. The audio backends will use **Core Audio** (`AudioUnit`, `AudioToolbox`) or a cross-platform abstraction over it.
- **SAPI TTS replacement** — macOS provides a native TTS API through `NSSpeechSynthesizer` (deprecated in macOS 14) or the newer `AVSpeechSynthesizer`. The `TTSManager` will select the correct backend via `#if defined(PLATFORM_APPLE)`.
- **File paths** — macOS uses POSIX paths. `std::filesystem` handles this transparently. Asset directories will resolve to the application bundle's `Contents/Resources/` folder.

---

### 4.7 iOS — Planned

iOS support targets **iOS 14.0 or later** on ARM64 iPhone and iPad hardware.

#### Planned Renderer on iOS

| Renderer | API | Notes |
| --- | --- | --- |
| **OpenGL ES 3.x** | via EGL / `EAGLContext` | Available on all iOS 14+ devices |

#### iOS-Specific Considerations

- **App Sandbox** — iOS applications run in a strict sandbox. File system access is limited to the app's designated directories. The `ExceptionHandler`'s crash log is written to `$TMPDIR` (the app's sandbox temp folder, which is guaranteed writable). All asset files must be packaged within the app bundle.
- **OpenGL ES context** — iOS uses `EAGLContext` (part of the `GLKit` framework) for OpenGL ES context creation, analogous to EGL on Android. The `EAGL` context must be destroyed and recreated on certain application lifecycle events (entering background, memory pressure warnings).
- **Audio** — `AVAudioEngine` or `AVAudioPlayer` (part of the `AVFoundation` framework) will replace DirectSound/XAudio2 for the iOS audio backend.
- **App Store requirements** — the iOS App Store SDK (`StoreKit`) is already planned for inclusion alongside the Steam SDK for the commercial release. It is excluded from all current builds.
- **Input** — on iOS, touch events replace keyboard and mouse input. The `KeyboardHandler` will receive touch-mapped virtual key events from UIKit (`UITouch`, `UIEvent`) that have been translated to the engine's standard key codes, allowing game logic that uses `IsKeyDown()` to work without modification.

---

### 4.8 Renderer-to-Platform Mapping

Not every renderer is available on every platform. The table below shows the complete supported mapping:

| Renderer | Windows | Linux | Android | macOS | iOS |
| --- | --- | --- | --- | --- | --- |
| DirectX 11 | Yes | No | No | No | No |
| DirectX 12 | Yes | No | No | No | No |
| OpenGL 4.x | Yes | Yes | No | Yes (4.1 max) | No |
| OpenGL ES 3.x | No | No | Yes | No | Yes |
| Vulkan | Yes | Yes | Yes (API 24+) | No | No |

This means a game targeting Windows, Linux, and Android can be covered entirely by the Vulkan backend — the same Vulkan source compiles for all three. A game targeting macOS and iOS needs the OpenGL / OpenGL ES path. A game targeting Windows exclusively has the full choice of all four backends.

---

### 4.9 Writing Platform-Safe Code

Any code added to CPGE that uses platform-specific APIs must be wrapped in the appropriate `#if defined(PLATFORM_*)` guard. The same applies to platform-specific file paths, audio calls, input calls, and thread management calls. Unwrapped platform-specific code will cause compilation failures on other platforms and is treated as a bug.

Example of correct platform-guarded code in a shared subsystem file:

```cpp
void SoundManager::InitializeAudioDevice(HWND hwnd)
{
#if defined(PLATFORM_WINDOWS)
    // DirectSound initialisation
    DirectSoundCreate8(nullptr, &m_pDirectSound, nullptr);
    m_pDirectSound->SetCooperativeLevel(hwnd, DSSCL_PRIORITY);

#elif defined(PLATFORM_LINUX)
    // ALSA / PulseAudio initialisation (to be implemented)

#elif defined(PLATFORM_ANDROID)
    // AAudio / OpenSL ES initialisation (to be implemented)

#elif defined(PLATFORM_APPLE)
    // Core Audio initialisation (to be implemented)

#else
    #error "SoundManager: No audio backend defined for this platform."
#endif
}
```

The `#error` directive at the bottom ensures that if CPGE is compiled on a platform that has not yet had its audio backend implemented, the compiler produces a clear, actionable error rather than silently compiling a build with no audio.

[Back to Table of Contents](#table-of-contents)

---

## 5. Build System & Compilation

CPGE uses **CMake 4.3.2** as its meta-build system, fronted by a convenience batch script (`cmake-build.bat`) that handles renderer selection, `Includes.h` patching, HLSL shader pre-compilation, and the full CMake + MSBuild pipeline. Understanding the build system deeply is a prerequisite for any work that touches source file lists, preprocessor guards, or project structure.

### 5.1 Prerequisites

Before building CPGE on Windows the following tools must be present:

| Tool | Version | Notes |
| --- | --- | --- |
| **CMake** | 4.3.2 | Discovered from `PATH` first; falls back to `D:\Programs\CMake\bin\cmake.exe` |
| **Visual Studio 2022** | Enterprise or Community | Must include the **Desktop Development with C++** workload |
| **MSBuild** | Bundled with VS2022 | Invoked internally by `cmake --build`; never called directly by contributors |
| **Windows 10/11 SDK** | Latest via VS Installer | Provides `fxc.exe` for HLSL shader pre-compilation; required for all DX builds |
| **Vulkan SDK** | Latest LunarG release | Required only for the Vulkan pipeline; provides `vulkan-1.lib`, `shaderc_shared.dll` |
| **GLEW** | 2.x (static, bundled) | Required only for the OpenGL pipeline; `glew32s.lib` pre-bundled under `lib\` |

> **Critical rule:** Never invoke MSBuild directly from a terminal. Always use `cmake-build.bat`. Invoking MSBuild by hand bypasses `Includes.h` patching, and the resulting binary will silently compile against whichever renderer token happened to be active in the header at the time — producing a binary that is either wrong or refuses to link.

### 5.2 Directory Layout

```text
CPGE2026\
├── cmake-build.bat                      ← Always use this to build
├── install-debug.bat                    ← Post-build asset deploy for Debug
├── install-release.bat                  ← Post-build asset deploy for Release
├── CMakeLists.txt                       ← CMake project definition
├── CrossPlatformGameEngine.vcxproj      ← Visual Studio project (IDE builds)
├── Directory.Build.targets              ← VisualD/incremental build fix
├── Includes.h                           ← Master include / renderer token header
├── BuildInfo.h                          ← Authoritative build number (auto-incremented)
├── Version.id                           ← Plain-text build counter
├── *.cpp / *.h                          ← Engine source files (root level)
├── Assets\                              ← Runtime assets: textures, shaders, models, music
│   └── Shaders\                         ← HLSL / GLSL source files
├── Docs\                                ← All subsystem documentation
├── History\                             ← Timestamped backup copies of every modified file
├── include\GL\                          ← Bundled GLEW headers
├── lib\                                 ← Bundled static libraries (glew32s.lib etc.)
├── build\                               ← CMake-generated solutions (auto-created)
│   ├── DX11\Debug\CrossPlatformGameEngine.sln
│   ├── DX11\Release\CrossPlatformGameEngine.sln
│   ├── DX12\Debug\CrossPlatformGameEngine.sln
│   ├── OpenGL\Debug\CrossPlatformGameEngine.sln
│   └── Vulkan\Debug\CrossPlatformGameEngine.sln
└── steam\                               ← Steam SDK (excluded from all builds until release)
```

> **Two-file sync rule:** When adding any new `.cpp` or `.h` file to the engine you must update **both** `CMakeLists.txt` (the `set(SOURCES ...)` block) **and** `CrossPlatformGameEngine.vcxproj` (`<ClCompile>` / `<ClInclude>` item groups). Always grep both files first — duplicate entries cause the `.vcxproj` to fail loading entirely, and an entry missing from `CMakeLists.txt` means CMake silently produces an executable that omits your file without warning.

### 5.3 cmake-build.bat — The Primary Build Script

`cmake-build.bat` is the single authorised entry point for all build operations. It accepts one renderer argument and one optional configuration:

```bat
cmake-build.bat <renderer> [Debug|Release]
```

| Argument | Accepted Values | Default |
| --- | --- | --- |
| Renderer | `dx11`, `dx12`, `opengl`, `vulkan`, `all` | *(required — error if omitted)* |
| Configuration | `debug`, `release` | `Debug` |

Arguments are case-insensitive. Examples:

```bat
:: Most common during development — DX11 Debug
cmake-build.bat dx11 debug

:: Vulkan Release build
cmake-build.bat vulkan release

:: Build all four renderer pipelines in Debug in sequence
cmake-build.bat all debug

:: Wipe all build artefacts and generated solutions
cmake-build.bat clean
```

#### 5.3.1 Single-Renderer Build — Step by Step

When a single renderer is requested (e.g. `cmake-build.bat dx11 debug`), the script executes the following sequence:

1. **Locate CMake.** Searches `PATH` first; falls back to `D:\Programs\CMake\bin\cmake.exe`. Aborts with a clear error if CMake is not found.
2. **Detect the OS.** Sets `DETECTED_OS=Windows` (or `Unknown` on non-Windows). DirectX renderers abort immediately if run on a non-Windows host.
3. **Map the renderer argument** to two internal variables:
   - `RENDERER` — the CMake string (`DX11`, `DX12`, `OpenGL`, `Vulkan`)
   - `RENDERER_DEFINE` — the preprocessor token (`__USE_DIRECTX_11__`, etc.)
4. **Kill stale compiler processes.** Calls the internal `:killcompiler` subroutine, which force-kills any running `cl.exe` and `mspdbsrv.exe` processes via `taskkill /F`. This releases file handles that a prior cancelled or failed build may have locked on `.obj`, `.pch`, or `.lib` files — preventing "file in use" errors at the start of the new build.
5. **Patch `Includes.h`.** Runs a PowerShell one-liner that:
   - Comments out **all** renderer `#define` lines in the Windows block of `Includes.h` using a single regex pass (`DIRECTX_11`, `DIRECTX_12`, `OPENGL`, `VULKAN`, `RADEON`).
   - Uncomments **only** the line for `RENDERER_DEFINE`.
   This makes the header consistent with what the CMake define injects, so the IDE and CMake builds agree on the active renderer. The patch is idempotent and reversible.
6. **Create the build directory** (`build\<Renderer>\<Config>\`) if it does not exist.
7. **Run CMake configure:** `cmake -S . -B build\<Renderer>\<Config> -G "Visual Studio 17 2022" -A x64 -DRENDERER:STRING=<Renderer>`. CMake reads `CMakeLists.txt`, resolves the renderer token, detects Vulkan SDK / GLEW / FXC, and generates the Visual Studio solution.
8. **Run CMake build:** `cmake --build build\<Renderer>\<Config> --config <Config> --parallel`. This internally calls MSBuild with multi-processor compilation (`/MP`). All compilation errors appear in the console.
9. **Run the post-build install script.** If `install-debug.bat` (or `install-release.bat`) exists and `SKIP_INSTALL` is not set, it is called to copy assets and shaders to the output directory. A warning is printed if the install script is absent — the build itself is still reported as successful.

#### 5.3.2 Building All Four Pipelines (`all`)

`cmake-build.bat all debug` (or `release`) iterates over the four renderer names (`dx11 dx12 opengl vulkan`) and calls the script recursively for each one. Key behaviours:

- DirectX pipelines are automatically skipped on non-Windows hosts — they will not error, they will print `[SKIP] dx11 (DirectX not supported on <OS>)`.
- `SKIP_VERSION_INCREMENT` is set on the second and subsequent pipelines so that `BuildInfo.h` is incremented only once per `all` invocation.
- After all pipelines complete, a one-line pass/fail summary is printed per pipeline.
- The post-build install script runs **once** at the end of the `all` sequence — only if every pipeline succeeded.

```text
============================================================
 Building ALL render pipelines  --  Config: Debug
============================================================

  ---- Building dx11 Debug ----
  ...
  ---- Building dx12 Debug ----
  ...
============================================================
 ALL BUILD SUMMARY  --  14/06/2026  13:22:41
   PASSED : dx11 dx12 opengl vulkan
============================================================
```

#### 5.3.3 Clean (`clean`)

`cmake-build.bat clean` deletes:

- The entire `build\` directory tree (all CMake-generated solutions and build artefacts).
- The `x64\` directory (artefacts from direct VS IDE builds).
- The `CrossPla.2bd3f178\` directory (VS incremental build cache).
- Stray `*.pdb`, `*.ilk`, `*.obj`, `*.pch`, and `*.idb` files in the project root.

A clean build is often necessary after switching renderers or after significant source list changes.

### 5.4 Renderer Selection — How It Works End to End

The renderer is selected **at compile time** by exactly one of the following preprocessor tokens:

| Token | Renderer | API Layer |
| --- | --- | --- |
| `__USE_DIRECTX_11__` | DirectX 11 | Direct3D 11, Direct2D 1.1, XAudio2, DirectSound |
| `__USE_DIRECTX_12__` | DirectX 12 | Direct3D 12 with 11on12 bridge for D2D/DWrite |
| `__USE_OPENGL__` | OpenGL | OpenGL 4.x via GLEW (static), GLFW |
| `__USE_VULKAN__` | Vulkan | Vulkan 1.x, DirectXMath, D2D/DWrite overlay via Win32 |

The token travels through the build system in three parallel channels:

**Channel 1 — CMake `add_compile_definitions()`**

`CMakeLists.txt` passes `${RENDERER_DEFINE}` (e.g. `__USE_DIRECTX_12__`) via `target_compile_definitions()`. Every translation unit compiled by CMake sees this definition injected by the compiler, not by any source header. This is the authoritative channel for CMake builds.

**Channel 2 — `Includes.h` header patch**

`cmake-build.bat` patches `Includes.h` via PowerShell so that the `#define` matching the requested renderer is uncommented and all others are commented out. This keeps the header consistent for IDE IntelliSense and for any tool that reads the source directly. The block that is patched looks like:

```cpp
// ── Renderer selection (patched by cmake-build.bat) ─────────────────────
    #define __USE_DIRECTX_11__
//#define __USE_DIRECTX_12__
//#define __USE_OPENGL__
//#define __USE_VULKAN__
```

**Channel 3 — Safety fallback guard in `Includes.h`**

A `#if !defined(...)` block at the bottom of the renderer-selection section issues a hard `#error` if none of the four tokens is defined. This catches the case where a developer builds with an IDE configuration that bypasses both channels 1 and 2 above:

```cpp
#if !defined(__USE_DIRECTX_11__) && !defined(__USE_DIRECTX_12__) && \
    !defined(__USE_OPENGL__)     && !defined(__USE_VULKAN__)
    #error "No renderer selected. Define exactly one __USE_<RENDERER>__ token."
#endif
```

#### How the Token Gates Code in Shared Files

Every file that contains renderer-specific code wraps those blocks with `#if defined(...)` guards. A typical shared file looks like:

```cpp
void MySubsystem::Init()
{
    #if defined(__USE_DIRECTX_11__)
        // D3D11-specific initialisation
    #elif defined(__USE_DIRECTX_12__)
        // D3D12-specific initialisation
    #elif defined(__USE_OPENGL__)
        // GL-specific initialisation
    #elif defined(__USE_VULKAN__)
        // Vulkan-specific initialisation
    #endif
}
```

Files that are entirely renderer-specific (e.g. `DX12Renderer.cpp`, `VULKAN_Renderer.cpp`) are compiled unconditionally — they guard their own internals with the token — but only one of them links meaningful code at a time because the rest become empty translation units guarded at the top of the file.

### 5.5 Debug vs Release Configurations — Compiler Flags in Detail

`CMakeLists.txt` applies the following MSVC compiler and linker options:

#### Always-active flags (Debug and Release)

| Flag | Purpose |
| --- | --- |
| `/W3` | Warning level 3 — reports most significant warnings |
| `/wd4244` | Suppresses C4244 (narrowing conversion) — expected in 3D maths code |
| `/Zc:__cplusplus` | Forces `__cplusplus` to report the actual standard (C++17 = `201703L`), not `199711L` |
| `/MP` | Multi-processor compilation — compiles translation units in parallel |
| `/nologo` | Suppresses the MSVC banner in build output |
| `/Zp16` | Aligns struct members on 16-byte boundaries — required for SIMD/SSE alignment of `XMMATRIX` and similar types |
| `/sdl` | Enables additional Security Development Lifecycle checks |
| `UNICODE`, `_UNICODE` | Enables the wide-character Win32 API surface (`wchar_t` strings throughout |
| `GLEW_STATIC` | Selects `glew32s.lib` (static) over the DLL import, preventing `__declspec(dllimport)` mismatches |

#### Debug-only flags

| Flag | Purpose |
| --- | --- |
| `/MDd` | Links the debug CRT (`msvcrtd.dll`) — enables heap validation and iterator checking |
| `/Od` | Disables all optimisation — ensures debugger step-through maps 1:1 to source |
| `/FS` | Forces synchronous PDB writes — prevents simultaneous write conflicts during parallel `/MP` builds |
| `/DEBUG` | Generates full PDB symbols for the linker output |
| `/ASSEMBLYDEBUG` | Embeds `DebuggableAttribute` to assist managed/mixed-mode debugging |
| `_DEBUG` | Activates `LOG_INFO`/`LOG_WARNING` log output, assert macros, the ExceptionHandler crash log, and the diagnostic overlay |
| `/MAP` | Generates a `.map` file next to the executable — useful for tracking symbol sizes |

#### Release-only flags

| Flag | Purpose |
| --- | --- |
| `/MD` | Links the release CRT (`msvcrt.dll`) |
| `/O2` | Maximum speed optimisation (enables `/Oi`, `/Ot`, and loop unrolling) |
| `/Oi` | Replaces standard library calls with compiler intrinsics where possible |
| `/Ob2` | Aggressive inlining — functions marked `inline` or `__forceinline` are expanded |
| `/GF` | Eliminates duplicate string constants (read-only string pooling) |
| `/GT` | Enables fibre-safe thread-local storage optimisation |
| `INTERPROCEDURAL_OPTIMIZATION` | Whole-program optimisation (LTCG) — the linker re-optimises across translation unit boundaries |
| `/OPT:REF` | Removes unreferenced functions and data from the linked binary |
| `/OPT:ICF` | Collapses identical COMDAT sections (function folding) |
| `NDEBUG` | Disables `assert()`, `_DEBUG` log output, crash log, and diagnostic overlays |

> **LIBCMT suppression:** `glew32s.lib` is built with the `/MT` static CRT. CPGE uses `/MD`. Without the `/NODEFAULTLIB:LIBCMT` linker flag the linker would emit LNK4098 warnings about conflicting CRT libraries. This flag is applied in both Debug and Release to suppress the noise without changing behaviour.

### 5.6 CMakeLists.txt — Structure and Role

`CMakeLists.txt` is the authoritative project description that CMake translates into a Visual Studio solution. Its sections, in order:

1. **Game identity** — `GAME_NAME` and `RENDERER` CMake cache variables. These drive the output executable name (`${RENDERER_PREFIX}${GAME_NAME}`) and the preprocessor define.
2. **Source list** — the `set(SOURCES ...)` block lists every `.cpp` and `.rc` file. All four renderer source trees are always listed; the renderer token in each file guards which code is actually compiled.
3. **`add_executable()`** — declares `CrossPlatformGameEngine WIN32 ${SOURCES}`. The `WIN32` flag sets the entry point to `WinMain` instead of `main`, suppressing the console subsystem window for Release builds (Debug still spawns a console via `_CONSOLE`).
4. **Output name** — `set_target_properties(...OUTPUT_NAME "${EXE_OUTPUT_NAME}")` produces the renderer-prefixed executable name.
5. **Vulkan SDK detection** — a four-step search: `VULKAN_SDK` env var → drive-root scan (`C:\..G:\VulkanSDK\*`) → `find_package(Vulkan)`. If Vulkan is required but not found, `FATAL_ERROR` prints a detailed install guide. The Vulkan SDK version is extracted from the path and printed to the console during configure.
6. **OpenGL version detection** — scans `include/GL/glew.h` for `GLEW_VERSION_X_Y` defines to determine the maximum OpenGL API version exposed by the bundled headers. On Linux/macOS, `pkg-config` is also queried.
7. **Include and library directories** — the project root (`CMAKE_CURRENT_SOURCE_DIR`), the bundled headers (`include\`), and the Vulkan SDK include path are added. The bundled `lib\` directory and Vulkan `Lib\` are added to the linker search path.
8. **shaderc linkage** — for Vulkan builds on Windows, `shaderc_sharedd.lib` (Debug) or `shaderc_shared.lib` (Release) is linked. A `POST_BUILD` command copies the matching `shaderc_shared[d].dll` from the Vulkan SDK `Bin\` directory to the executable output folder so the exe finds it at runtime.
9. **MSVC compiler options** — `/W3`, `/Zp16`, `/MP`, per-config `/MDd` vs `/MD`, optimisation and link flags as described in section 5.5.
10. **HLSL shader pre-compilation** — a `PRE_BUILD` custom command compiles all `Assets\Shaders\*.hlsl` files to `.cso` bytecode using `fxc.exe` (see section 5.9).
11. **Windows system libraries** — `d3d11.lib`, `d3d12.lib`, `dxgi.lib`, `d2d1.lib`, `dwrite.lib`, `dsound.lib`, `winmm.lib`, `opengl32.lib`, `vulkan-1.lib`, and others are linked depending on the renderer.

### 5.7 Debug vs Release — Behavioural Differences at Runtime

Beyond compiler flags, Debug and Release produce different engine behaviours at runtime:

| Behaviour | Debug | Release |
| --- | --- | --- |
| Optimisation | None (`/Od`) — source-level debugger step-through | Full speed (`/O2`, LTCG, inlining) |
| CRT | Debug CRT — heap validation, iterator checking | Release CRT — no overhead |
| PDB symbols | Full PDB — breakpoints, watch windows, call stacks in VS | Stripped — no symbols |
| ExceptionHandler | Active — writes crash log with 25 stack frames + breadcrumb trail to disk | Inactive |
| Diagnostic overlay | Active — build number, FPS, renderer name, frame time on screen | Inactive |
| `LOG_INFO` / `LOG_WARNING` | Printed to debug output and log file | Silent |
| `LOG_ERROR` / `LOG_CRITICAL` | Active in both configurations | Active in both |
| Assert macros | Trigger breakpoint + log on failure | Compiled out |
| `_DEBUG` macro | Defined — enables all conditional debug code | Not defined |
| `NDEBUG` macro | Not defined | Defined — disables standard library assertions |
| Binary size | Larger — debug symbols, no dead-code stripping | Smallest — `/OPT:REF /OPT:ICF` remove unused code |
| Map file | Generated — `CrossPlatformGameEngine.map` at project root | Not generated |

### 5.8 Visual Studio IDE Builds

The CMake-generated solution files under `build\<Renderer>\<Config>\CrossPlatformGameEngine.sln` can be opened in Visual Studio 2022 directly. When opened:

- The `.vcxproj` already carries the correct include paths, preprocessor defines (including the renderer token injected by CMake), and library link paths for the selected renderer.
- Building from within the IDE invokes MSBuild via the same `.vcxproj`; the renderer token is embedded so no manual `Includes.h` edits are needed for that session.
- Switching renderers from the IDE requires either:
  1. Generating a new CMake solution via `cmake-build.bat <new-renderer> debug` (recommended), or
  2. Manually editing the `Preprocessor Definitions` field in the project properties and uncommenting the matching `#define` in `Includes.h`.

#### `Directory.Build.targets` — the VisualD Fix

A `Directory.Build.targets` file in the project root patches the MSBuild property graph to resolve an incompatibility between CMake-generated `.vcxproj` files and the VisualD extension (a D/C++ hybrid IDE plugin). Without this file, incremental builds from the Visual Studio IDE can silently recompile all translation units even when no source has changed. The fix is transparent — it requires no action from contributors.

#### IDE-Only Builds (Bypassing cmake-build.bat)

If `cmake-build.bat` has not been run first, the `Includes.h` header will not have been patched. In that case, manually uncomment exactly one renderer `#define` in `Includes.h` before building:

```cpp
    #define __USE_DIRECTX_11__   // ← uncomment this line for a DX11 IDE build
//#define __USE_DIRECTX_12__
//#define __USE_OPENGL__
//#define __USE_VULKAN__
```

Leaving more than one uncommented results in a compile error — all shared files assume exactly one token is active.

### 5.9 HLSL Shader Pre-Compilation

All HLSL shaders in `Assets\Shaders\` are compiled to DirectX Shader Object (`.cso`) bytecode as a `PRE_BUILD` step before any C++ source file is compiled. The compiler used is `fxc.exe` (the DirectX effect compiler, bundled with the Windows SDK).

**`fxc.exe` detection — four-priority search chain**

`CMakeLists.txt` searches for `fxc.exe` in the following order, stopping at the first hit:

1. **VS developer environment variables** — `WindowsSdkBinPath` and `WindowsSdkDir` + `WindowsSDKVersion`, set by `vcvars64.bat`. These always point to the exact SDK version in use.
2. **CMake VS-generator detected version** — `CMAKE_VS_WINDOWS_TARGET_PLATFORM_VERSION` is used to build a path under both `Program Files` and `Program Files (x86)`.
3. **Windows registry** — `HKEY_LOCAL_MACHINE\SOFTWARE\Microsoft\Windows Kits\Installed Roots\KitsRoot10` is read to find the SDK install root; all versioned `bin\10.*\x64\` subdirectories are searched.
4. **Broad glob** — both `Program Files` roots are searched recursively for `Windows Kits\10\bin\10.*\x64\fxc.exe`.

If `fxc.exe` is still not found after all four searches, CMake issues a `FATAL_ERROR` with a detailed install guide explaining how to add it via the Visual Studio Installer or standalone SDK download.

#### Shader Compilation at Build Time

Each `.hlsl` file is compiled with a command of the form:

```bat
fxc.exe /T vs_5_0 /E VSMain /Fo output\VertexShader.cso Assets\Shaders\VertexShader.hlsl
fxc.exe /T ps_5_0 /E PSMain /Fo output\PixelShader.cso  Assets\Shaders\PixelShader.hlsl
```

The `/T` flag specifies the shader target profile (`vs_5_0` = Vertex Shader Model 5, `ps_5_0` = Pixel Shader Model 5). The `.cso` files are written to the executable output directory so the engine can load them at startup with `D3DReadFileToBlob()`.

Vulkan shaders (GLSL/SPIR-V) are handled differently: they are compiled at runtime by `shaderc` when the Vulkan renderer initialises.

### 5.10 Output Executables

After a successful build, the executable is placed in:

```text
build\<Renderer>\<Config>\<ExeName>\<Config>\<ExeName>.exe
```

The executable name is composed of the renderer prefix and the `GAME_NAME` CMake variable:

| Renderer | Executable |
| --- | --- |
| DirectX 11 | `DXCPGE.exe` |
| DirectX 12 | `DX12CPGE.exe` |
| OpenGL | `OpenGLCPGE.exe` |
| Vulkan | `VulkanCPGE.exe` |

`.cso` shader files are placed alongside the executable. `shaderc_shared[d].dll` is copied there automatically by the `POST_BUILD` step for Vulkan builds.

To rename the shipped game, change the `GAME_NAME` CMake cache variable (`CMakeLists.txt` line 9), update the matching `#define GAME_NAME` in `Includes.h`, and update `<GameName>` in `CrossPlatformGameEngine.vcxproj`.

### 5.11 Adding New Source Files

Any new `.cpp` or `.h` file added to the engine requires **both** of the following edits before the next build:

1. **`CMakeLists.txt`** — add the filename to the `set(SOURCES ...)` block. Without this, CMake's generated solution omits the file entirely and the executable silently links without it.
2. **`CrossPlatformGameEngine.vcxproj`** — add a matching `<ClCompile Include="NewFile.cpp" />` or `<ClInclude Include="NewFile.h" />` item. Without this, Visual Studio IDE builds cannot see or compile the file, and the project may fail to load if a duplicate is introduced.

Always `grep` both files for the new filename before adding it — adding a filename that already exists creates a duplicate entry, which causes the `.vcxproj` to fail loading entirely.

### 5.12 Build Troubleshooting

| Symptom | Likely Cause | Fix |
| --- | --- | --- |
| `#error "No renderer selected"` | No renderer token defined — build bypassed `Includes.h` patching | Uncomment the correct `#define` in `Includes.h` or run `cmake-build.bat` |
| `LNK1104: cannot open file 'vulkan-1.lib'` | Vulkan SDK not installed or `VULKAN_SDK` not set | Install LunarG Vulkan SDK; restart terminal; re-run `cmake-build.bat vulkan` |
| `CANNOT Compile Resources - Please Install MSSDK` | `fxc.exe` not found | Add "HLSL Tools" via VS Installer or install the standalone Windows SDK |
| `EBUSY` / file locked after Ctrl+C | `cl.exe` still holds object file handles | `cmake-build.bat` kills `cl.exe` at startup automatically; if running manually, terminate `cl.exe` and `mspdbsrv.exe` via Task Manager |
| `.vcxproj` fails to load | Duplicate `<ClCompile>` or `<ClInclude>` entry | `grep` the `.vcxproj` for the duplicated filename and remove the extra entry |
| Executable links but renders black screen | Wrong renderer token active (e.g. DX11 token with DX12 `.sln`) | Run `cmake-build.bat <correct-renderer>` to regenerate and re-patch |
| `LNK4098: defaultlib 'LIBCMT' conflicts` | GLEW static lib CRT mismatch | Already suppressed via `/NODEFAULTLIB:LIBCMT`; should not appear with current `CMakeLists.txt` |

[Back to Table of Contents](#table-of-contents)

---

## 6. Renderer Architecture — Multi-Backend Overview

CPGE's rendering layer is built around a common abstract interface (`Renderer`) that all four backends implement. Game code, scene management, the FX manager, and the GUI system call through the `Renderer` interface and never reference a backend type directly — the concrete renderer (`DX11Renderer`, `DX12Renderer`, `OpenGLRenderer`, `VulkanRenderer`) is determined at startup from `GameConfig.cfg` and held in a `std::shared_ptr<Renderer> renderer` global.

Every backend shares the same:

- Abstract `Renderer` base class and virtual method table (`Renderer.h`).
- Per-frame render pipeline in a dedicated `*RenderFrame.cpp` file (included into the renderer translation unit at compile time, not as a separate `.obj`).
- Fixed constant-buffer and texture-slot layout (see tables below) so shaders are portable with minimal changes.
- `RendererFactory` (`RendererFactory.cpp`) for instantiation and hardware support checking.
- Public API for camera, models, lighting, FX, 2D text/blit operations, scissor clipping, and screen-mode management.

### 6.1 The Renderer Abstract Base Class

**Source file:** [Renderer.h](Renderer.h)

`Renderer` is a pure-virtual abstract base class. All concrete backends inherit it publicly and override every virtual method. The class is declared with a `protected` default constructor so it can only be instantiated via its derived classes.

#### Key virtual methods

| Method | Purpose |
| --- | --- |
| `Initialize(HWND, HINSTANCE)` | Full device + swap chain + subsystem init for the selected backend |
| `RenderFrame()` | Per-frame render loop — runs as a dedicated renderer thread when `RENDERER_IS_THREAD` is defined |
| `LoaderTaskThread()` | Background IO loader thread entry point — loads textures / geometry off the render thread |
| `Resize(w, h)` | Rebuilds swap chain, RTVs, depth-stencil and all dependent resources for a new window size |
| `SetFullScreen()` / `SetFullExclusive(w,h)` / `SetWindowedScreen()` | Display-mode transitions with fence draining and safe resource teardown |
| `WaitForGPUToFinish()` | Blocks the CPU until all outstanding GPU work is complete — used before Cleanup |
| `DrawRectangle` / `DrawCircle` / `DrawMyText` / `DrawTexture` | 2D drawing primitives dispatched through the Direct2D or OpenGL 2D path |
| `DrawMyTextStyled` | Text rendering with per-call `TextRenderStyle` (font name, size, bold, italic, underline, centring) |
| `PushClipRect` / `PopClipRect` | Scissor rectangle management for GUI tab-content clipping |
| `GetDevice()` / `GetDeviceContext()` / `GetSwapChain()` | Return `void*` pointers castable to the backend's COM smart-pointer type |
| `Cleanup()` | Ordered teardown: GPU drain → release resources → null COM pointers |

#### Key public state

| Member | Type | Purpose |
| --- | --- | --- |
| `bIsInitialized` | `std::atomic<bool>` | Set once `Initialize()` completes; guards render-thread startup |
| `bIsDestroyed` | `std::atomic<bool>` | Set when Cleanup begins; prevents double-teardown |
| `bIsMinimized` | `std::atomic<bool>` | Suppresses GPU work when the window is minimised |
| `RenderType` | `RendererType` enum | Identifies the active backend (`RT_DirectX11`, `RT_DirectX12`, `RT_OpenGL`, `RT_Vulkan`) |
| `myCamera` | `Camera` | The 3D camera object — same type used by FX, models, and the scene manager |
| `bWireframeMode` | `bool` | Runtime wireframe toggle via F2; propagates to the 3D rasteriser state |
| `bDebugOSDActive` | `bool` | Runtime diagnostic overlay toggle via F12 |

#### The 2D blit queue

All renderers expose a typed 2D blit queue backed by a `GFXObjQueue[MAX_2D_IMG_QUEUE_OBJS]` array (default capacity: 512 slots). Each entry carries:

- `BlitObj2DType` — category (player, enemy, text, GUI button, progress bar, etc.)
- `BlitObj2DDetails` — position, size, animation frame index, collidability flag
- `BlitPhaseLevel` — render order (1–5); higher phases render on top of lower
- `CanBlitType` — whether the entry is consumed once or persists across frames

The queue is sorted by `BlitPhaseLevel` each frame. The 2D layer renders after all 3D and FX work, ensuring GUI and HUD are always drawn on top.

#### The render loop (7-step pipeline — DX11 reference)

The canonical per-frame order, as documented in [DXRenderFrame.cpp](DXRenderFrame.cpp):

1. **Safety guards + exclusive lock** — acquire `s_renderMutex`, check `bIsInitialized`, `bIsMinimized`, `bResizeInProgress`.
2. **Clear + delta-time** — clear render target and depth-stencil; calculate delta time for animation and FX updates.
3. **Background image** — `RenderBackgroundImage()` via Direct2D before any 3D work (scene-transition guard applied).
4. **3D scene** — `OMSetRenderTargets`, 3D model draw calls, animation, lighting (`RenderGamePlay()`).
5. **FX layer** — `fxManager.Render()` — particles, starfield, warp dot tunnel, fade overlays, and other D3D/D2D effects.
6. **GUI + text + 2D overlays** — Direct2D layer: GUI windows, FPS counter, cursor, recording indicator, debug OSD.
7. **Present** — `IDXGISwapChain::Present(1, 0)` (VSync on) or `Present(0, 0)` (VSync off as configured).

All other backends (DX12, OpenGL, Vulkan) follow the same 7-step ordering, with API-specific equivalents at each step.

### 6.2 Shared Slot Layout

The constant-buffer and texture-slot layout is fixed and identical across all four backends so that shaders can be ported between them with minimal changes.

#### Constant-buffer slots

| Slot | Purpose |
| --- | --- |
| `b0` | World / View / Projection matrix constant buffer |
| `b1` | Per-model light buffer |
| `b2` | Debug information buffer |
| `b3` | Global directional light buffer |
| `b4` | Material properties buffer |
| `b5` | Environment / skybox settings buffer |
| `b6` | Shadow map constant buffer |

#### Texture slots (pixel shader)

| Slot | Purpose |
| --- | --- |
| `t0` | Diffuse / Albedo texture |
| `t1` | Normal map |
| `t2` | Metallic map |
| `t3` | Roughness map |
| `t4` | Ambient Occlusion (AO) map |
| `t5` | Environment / reflection cube map |
| `t6` | Gloss / smoothness map |
| `t7` | Emissive map |
| `t8` | Shadow depth map (PCF) |

### 6.3 DirectX 11 Renderer

**Source files:** [DX11Renderer.cpp](DX11Renderer.cpp) / [DX11Renderer.h](DX11Renderer.h), [DXRenderFrame.cpp](DXRenderFrame.cpp)

The DirectX 11 renderer is the primary, fully-featured backend and the reference implementation against which all subsystems are first developed and tested. It is the most mature pipeline and exercises the widest breadth of the engine's feature set.

#### Device stack

| Object | Role |
| --- | --- |
| `ID3D11Device` | Core GPU device — creates resources (buffers, textures, shaders, state objects) |
| `ID3D11DeviceContext` | Immediate context — submits draw calls, sets pipeline state, maps buffers |
| `IDXGISwapChain1` | DXGI 1.2 flip-model swap chain (`DXGI_SWAP_EFFECT_FLIP_DISCARD`) — low-latency presentation with the DWM compositor |
| `ID3D11RenderTargetView` | View into the back buffer used as the colour render target |
| `ID3D11DepthStencilView` | View into the depth-stencil buffer; recreated on every resize |
| `ID2D1DeviceContext` | Direct2D 1.1 device context sharing the same DXGI surface as the swap chain — zero-copy 2D rendering |
| `IDWriteFactory` | DirectWrite factory for high-quality text layout, font enumeration, and text measurement |

#### 2D/3D layer sharing — zero-copy compositing

The key architectural detail in the DX11 path is that the 3D swap-chain back buffer and the Direct2D render target are the **same DXGI surface**. The DX11 device context writes 3D output to the back buffer; then Direct2D wraps that same surface as a `D2D1_BITMAP_PROPERTIES1` compatible target and draws 2D content directly on top — no GPU-to-CPU readback, no intermediate blit. The surface goes straight to `Present()` with both layers composited on the GPU.

#### Audio integration

The DX11 path initialises both audio subsystems:

- **XAudio2** — used by `XMMODPlayer` for the software XM tracker mixing pipeline. XAudio2 provides a callback-driven audio graph: the XM player submits PCM buffers to an `IXAudio2SourceVoice` which XAudio2 mixes and sends to the master voice and hardware output.
- **DirectSound** — used by `SoundManager` for SFX playback. Each sound effect is a `IDirectSoundBuffer8` with its own volume, pan, and frequency controls.

#### Window resizing

When the window is resized, DX11 executes the following sequence:

1. Set `bResizeInProgress = true` to block the render thread.
2. Drain the GPU via `WaitForGPUToFinish()`.
3. Release the RTV, DSV, and any Direct2D resources holding references to the back buffer.
4. Call `IDXGISwapChain::ResizeBuffers(0, newW, newH, DXGI_FORMAT_UNKNOWN, 0)` — passing 0 for count and format preserves the existing buffer count and format.
5. Recreate RTV, DSV, Direct2D render target, and viewport.
6. Clear `bResizeInProgress` to resume rendering.

#### Thread model

`RenderFrame()` is defined as a dedicated renderer thread when `RENDERER_IS_THREAD` is active in `Renderer.h`. The thread runs continuously; it is paused via `WaitToFinishThenPauseThread()` during scene transitions, resizes, and fullscreen mode changes to prevent GPU race conditions.

A second thread, `LoaderTaskThread()`, handles IO-bound work (texture uploads, geometry uploads, scene cache reads). It runs on the loader thread registered in `ThreadManager` and coordinates with the render thread via `s_loaderMutex` and `bIsRendering` atomic drain patterns.

### 6.4 DirectX 12 Renderer

**Source files:** [DX12Renderer.cpp](DX12Renderer.cpp) / [DX12Renderer.h](DX12Renderer.h), [DX12RenderFrame.cpp](DX12RenderFrame.cpp), [DX12Models.cpp](DX12Models.cpp), [DX12FXManager.cpp](DX12FXManager.cpp)

The DirectX 12 backend implements the full explicit command-queue model that DX12 requires. Unlike DX11 where the driver manages resource state implicitly, DX12 requires the application to track every resource state and issue explicit `ResourceBarrier` transitions.

Please note: Due to me NOT having a true supportive DirectX 12 Video Card and Computer System, I cannot fully utilise its full potential as of yet, as currently, my video card does not support FULL DX12.  A Donation of any kind would be greatly appreciated so I can achieve this goal for everyone and that all donations can be made here [Ultimanium Donation Page](https://www.ultimanium.com/index.php?action=makedonation) - A Special thank you to all who has provided donations for the cause.  More information about Donations and support can be [Clicked Here](#39-donations-and-support).

#### Command recording and submission

Each frame, CPGE:

1. Waits on the per-frame fence to confirm the GPU has finished using the previous frame's command allocator.
2. Calls `ID3D12CommandAllocator::Reset()` to reclaim its memory.
3. Opens the `ID3D12GraphicsCommandList`, records all draw calls (resource barriers, PSO binds, root constant-buffer updates, draw indexed calls), closes the list.
4. Submits the list via `ID3D12CommandQueue::ExecuteCommandLists()`.
5. Calls `IDXGISwapChain3::Present()`.
6. Signals the fence with `ID3D12CommandQueue::Signal()`.

This **double-buffered allocator** pattern — one allocator per back buffer, reset only after its fence is signalled — means the CPU never stalls waiting for the GPU at the start of a new frame unless the GPU is more than one frame behind (which indicates a genuine perf problem).

#### Resource binding

DX12 uses an explicit **descriptor heap** model. CPGE maintains:

- **CBV/SRV/UAV heap** — constant-buffer views (one per constant-buffer slot `b0`–`b6`) and shader-resource views for all textures (`t0`–`t8`) are written as descriptors into this heap at texture-load time.
- **RTV heap** — one render-target view descriptor per back buffer.
- **DSV heap** — one depth-stencil view descriptor.

A **root signature** describes the binding layout expected by the shaders: which descriptor tables map to which parameter slots, and where inline root constants live. All PSOs in CPGE share a single root signature.

**Pipeline State Objects (PSOs)** bundle the vertex and pixel shader bytecode, input layout, blend state, depth-stencil state, rasteriser state, and render-target format into an immutable GPU object. PSOs are created once during `Initialize()` from pre-compiled `.cso` bytecode (see section 5.9) and cached for the application lifetime.

#### 2D overlay — 11on12 bridge

DX12 provides no 2D drawing API. CPGE uses the `D3D11On12CreateDevice()` pattern:

1. A wrapped DX11 device is created over the DX12 command queue at startup.
2. Each back-buffer resource (`ID3D12Resource`) is wrapped via `ID3D11On12Device::CreateWrappedResource()` to produce an `ID3D11Resource` view of it.
3. Before the 2D layer, the DX12 resource is transitioned to `D3D12_RESOURCE_STATE_RENDER_TARGET` and acquired by the 11on12 device.
4. Direct2D and DirectWrite render to the wrapped resource.
5. The resource is released back to DX12 and transitioned to `D3D12_RESOURCE_STATE_PRESENT` before `IDXGISwapChain::Present()`.

This produces the same 2D text and GUI quality as the DX11 path with no visible difference to the end user.

#### Performance-critical design decisions

- All COM objects that would otherwise be allocated per frame inside draw calls (format converters, text format objects, brush objects) are hoisted to class-member `ComPtr<>` fields and initialised once. Explicit `Reset()` is called in `Cleanup()` and `Resize()`. This eliminated both per-frame heap churn and the clean-exit crashes that occurred when the allocator loop ran during shutdown.
- `RefreshDX12Textures()` is called after any post-`Setup()` texture rebind to re-upload SRV descriptors to the CBV/SRV/UAV heap. Missing this call produces a grey render (sampling from an empty descriptor slot).

### 6.5 OpenGL Renderer

**Source files:** [OpenGLRenderer.cpp](OpenGLRenderer.cpp) / [OpenGLRenderer.h](OpenGLRenderer.h), [OpenGLRenderFrame.cpp](OpenGLRenderFrame.cpp), [OpenGLModels.cpp](OpenGLModels.cpp), [OpenGLFXManager.cpp](OpenGLFXManager.cpp), [OpenGLCamera.cpp](OpenGLCamera.cpp)

The OpenGL backend uses OpenGL 4.x via **GLEW 2.x** (statically linked, `GLEW_STATIC` — uses `glew32s.lib`) and a GLFW window context for window management and OS event dispatch. OpenGL was chosen as the cross-platform path because it runs on Windows, Linux, Android, macOS, and iOS without requiring a vendor-specific SDK.

#### Buffer objects

All mesh geometry is stored in OpenGL buffer objects:

- **VAO (Vertex Array Object)** — captures the vertex attribute layout (position, normal, UV, tangent) so it only needs to be described once per mesh.
- **VBO (Vertex Buffer Object)** — the raw interleaved vertex data on the GPU.
- **EBO (Element Buffer Object)** — 32-bit index buffer; all mesh draws use `glDrawElements()`.

#### Uniform Buffer Objects (UBOs) and std140 layout

Shader constants are uploaded via UBOs that mirror the DX11 constant-buffer slots. The `std140` layout rule governs how GLSL places struct members:

- Scalar arrays have a base alignment and stride of **16 bytes per element** regardless of the element's natural size. A `float[4]` array occupies 64 bytes, not 16.
- `mat4` members are column-major in GLSL but CPGE's `ModelInfo` matrices are stored row-major (matching DirectX convention). Matrices are uploaded **raw without an implicit transpose** — the shader is written to match the memory layout, not the other way around.
- This convention is documented in engine memory (see [OpenGL matrix & texture conventions](../memory/project_opengl_matrix_texture_conventions.md)).

#### GLSL shader pipeline

GLSL shader source files (`.glsl`) live in `Assets/Shaders/`. At startup, the OpenGL renderer:

1. Reads each `.glsl` file from disk via `FileIO`.
2. Compiles it with `glShaderSource()` + `glCompileShader()`.
3. Links pairs into a `GLuint` program object with `glLinkProgram()`.
4. On compile or link error, queries the info log via `glGetShaderInfoLog()` / `glGetProgramInfoLog()`, reports it through the `Debug` system, and substitutes the colour-coded error shader (solid magenta) so the application remains running.
5. Queries all uniform block indices and binds them to the UBO binding points matching the DX11 slot convention.

#### Texture management and the RefreshOpenGLTextures() rule

Texture units follow the same slot assignment as DX11: `GL_TEXTURE0` = diffuse, `GL_TEXTURE1` = normal map, and so on up to `GL_TEXTURE8` = shadow depth. After any texture rebind operation (new texture loaded, scene reload, cache restore), `RefreshOpenGLTextures()` **must** be called to re-apply all sampler bindings. Omitting this call causes samplers to read from previously-bound textures or stale state.

UV wrap modes per texture are controlled via `ModelInfo::uvWrapU` / `ModelInfo::uvWrapV` (values map to `GL_REPEAT`, `GL_CLAMP_TO_EDGE`, etc.), consistent with the DX11 and Vulkan paths. The wrap mode is applied via `glTexParameteri()` on the texture object, not the sampler.

#### 2D layer

On Windows, the OpenGL renderer uses the same D2D/DWrite 11on12 overlay pattern as DX12 — DXGI interop is available even for an OpenGL context. On Linux and Android, a CPU-rasterised Direct2D fallback path is used (stub implementation pending full port).

#### Additional linking (Windows)

Beyond `opengl32.lib` and `glew32s.lib`, the OpenGL build links:

- `glu32.lib` — GLU utilities.
- `gdiplus.lib` — GDI+ used by the texture loader for non-DDS image formats.
- `dxgi.lib` — for GPU adapter enumeration and VRAM capacity reporting (used in the diagnostics overlay).

### 6.6 Vulkan Renderer

**Source files:** [VULKAN_Renderer.cpp](VULKAN_Renderer.cpp) / [VULKAN_Renderer.h](VULKAN_Renderer.h), [VULKAN_RenderFrame.cpp](VULKAN_RenderFrame.cpp), [VulkanModels.cpp](VulkanModels.cpp), [VULKAN_FXManager.cpp](VULKAN_FXManager.cpp), [VulkanCamera.cpp](VulkanCamera.cpp)

The Vulkan backend uses the LunarG Vulkan SDK (`vulkan-1.lib`) and is the most explicitly managed of the four pipelines. Every resource, synchronisation primitive, and command buffer must be created and destroyed by the application.

#### Initialisation chain

The Vulkan backend initialises in this order:

1. **`VkInstance`** — created with the application name, engine name, and required instance extensions (`VK_KHR_surface`, `VK_KHR_win32_surface` on Windows). In Debug builds, `VK_EXT_debug_utils` is added and `VK_LAYER_KHRONOS_validation` is enabled via `k_validationLayers`.
2. **Debug messenger** — `VkDebugUtilsMessengerEXT` is registered to route Vulkan validation errors and warnings through the `Debug` system's log. Only active when `k_enableValidation = true` (Debug builds only, controlled by `_DEBUG`).
3. **`VkSurfaceKHR`** — created via `vkCreateWin32SurfaceKHR` on Windows; platform-specific surface creation on Linux/Android.
4. **Physical device** — all available GPUs are enumerated; a score function prefers discrete GPUs over integrated ones, and verifies required device extensions (`VK_KHR_swapchain`) and queue families.
5. **Logical device** (`VkDevice`) — created with graphics queue family and presentation queue family. If they are the same family (typical on Windows), one queue is used for both.
6. **`VkSwapchainKHR`** — triple-buffered where the surface supports it; surface format `VK_FORMAT_B8G8R8A8_SRGB` / `VK_COLOR_SPACE_SRGB_NONLINEAR_KHR`; present mode `VK_PRESENT_MODE_FIFO_KHR` (VSync) or `VK_PRESENT_MODE_MAILBOX_KHR` (low-latency) as configured.
7. **Render pass** — a single render pass with a colour attachment (swap-chain image format) and a depth attachment (`VK_FORMAT_D32_SFLOAT`).
8. **Framebuffers** — one `VkFramebuffer` per swap-chain image, each referencing its image view and the shared depth image view.
9. **Command pools + buffers** — one `VkCommandPool` per thread; one primary `VkCommandBuffer` per frame in flight.
10. **Descriptor set layout** — describes the binding schema: UBO at binding 0, combined image-samplers at bindings 1–9 (mirroring `t0`–`t8`).
11. **Descriptor pool + sets** — one descriptor set per swap-chain image; updated via `vkUpdateDescriptorSets()` when textures are bound.
12. **Pipeline layout + `VkPipeline`** — the pipeline encodes vertex input state, rasteriser state, depth-stencil state, and colour blend state in an immutable object. GLSL shaders are compiled to SPIR-V at runtime via `shaderc` (see below).

#### GLSL to SPIR-V — runtime shader compilation

Unlike DX11/DX12 (which load pre-compiled `.cso` bytecode), the Vulkan renderer compiles GLSL shaders to SPIR-V at startup using **`shaderc`** (the runtime shader compiler bundled in the LunarG Vulkan SDK):

1. GLSL source is read from `Assets/Shaders/`.
2. `shaderc::Compiler::CompileGlslToSpv()` produces a `std::vector<uint32_t>` SPIR-V binary.
3. A `VkShaderModule` is created from the SPIR-V binary.
4. The shader module is referenced in the `VkPipelineShaderStageCreateInfo` for the pipeline.
5. The module may be destroyed after the pipeline is created.

If `shaderc` is not present (e.g. Vulkan SDK not installed), the renderer falls back to loading pre-compiled SPIR-V `.spv` files if they exist alongside the `.glsl` source.

#### Synchronisation model

Per-frame synchronisation uses both semaphores and fences:

- **`imageAvailableSemaphore`** — signalled by `vkAcquireNextImageKHR()` when a swap-chain image is ready to render into.
- **`renderFinishedSemaphore`** — waited on by `vkQueuePresentKHR()` to ensure rendering is complete before presentation.
- **In-flight fence** — signalled by the queue submission; waited on at the start of the next frame that would reuse the same command buffer. This prevents overwriting a command buffer the GPU is still reading.

#### 2D overlay on Windows

The Vulkan render path on Windows uses the same D2D/DWrite overlay as the DX12 path: a DX11on12 device is created over the Vulkan queue (via a DXGI-compatible surface), and Direct2D renders text and GUI into the shared surface before `vkQueuePresentKHR()`.

#### Render parity requirement

The Vulkan render frame ([VULKAN_RenderFrame.cpp](VULKAN_RenderFrame.cpp)) must remain in structural sync with the DX11 render frame ([DXRenderFrame.cpp](DXRenderFrame.cpp)). Whenever a visual feature is added to the DX11 path (starfield, console overlay, loading text, etc.) it must be ported to the Vulkan path before that task is marked complete. The 7-step pipeline order is the same in both files.

### 6.7 RendererFactory — Instantiation and Hardware Checking

**Source file:** [RendererFactory.cpp](RendererFactory.cpp)

`RendererFactory.cpp` contains a single function: `CreateRendererInstance()`. It is called during engine startup, before `Initialize()`, to select and instantiate the correct concrete renderer.

#### How instantiation works

1. `Configuration::ValidateRendererForPlatform(config.myConfig.rendererType)` converts the integer from `GameConfig.cfg` to a platform-legal renderer index. On Linux/Android, for example, DX indices 0 and 1 are re-mapped to OpenGL/Vulkan.
2. A platform-keyed `switch` statement selects the renderer:

   ```cpp
   // Windows renderer map: 0=DX11, 1=DX12, 2=OpenGL, 3=Vulkan
   switch (rendererType) {
       case 0: renderer = std::make_shared<DX11Renderer>();   break;
       case 1: renderer = std::make_shared<DX12Renderer>();   break;
       case 2: renderer = std::make_shared<OpenGLRenderer>(); break;
       case 3: renderer = std::make_shared<VulkanRenderer>(); break;
   }
   ```

3. Before constructing a DX11 or DX12 renderer, a lightweight hardware support check is performed:
   - **`IsDX11Supported()`** — calls `D3D11CreateDevice()` with `D3D_DRIVER_TYPE_HARDWARE` and checks that the returned feature level is `D3D_FEATURE_LEVEL_11_0` or higher.
   - **`IsDX12Supported()`** — enumerates DXGI adapters via `IDXGIFactory4`, skips software adapters, and calls `D3D12CreateDevice()` with `D3D_FEATURE_LEVEL_12_0` to verify DX12 support.
4. If the hardware check fails, `ShowUnsupportedRendererMessage()` displays a `MessageBoxW` error dialog naming the unsupported API and the engine exits cleanly.
5. On success, `renderer` is populated and a `LOG_INFO` message is written via `debug.logLevelMessage()`.

#### Platform-renderer mapping

| Platform | Valid renderer indices |
| --- | --- |
| Windows | 0 = DX11, 1 = DX12, 2 = OpenGL, 3 = Vulkan |
| Linux / Android | 0 = OpenGL, 1 = Vulkan |
| macOS / iOS | 0 = OpenGL (only) |

The factory validates the `rendererType` value against the compiled-in renderer token. If the config requests DX11 but the build token is `__USE_VULKAN__`, the case for DX11 is absent from the `switch` (it is inside `#if defined(__USE_DIRECTX_11__)`), and the `default:` branch logs a critical error and exits. This prevents a DX12 binary from accidentally initialising an OpenGL renderer because the `rendererType` field was set to 2 in `GameConfig.cfg`.

[Back to Table of Contents](#table-of-contents)

---

## 7. Shader Management System

**Source files:** [ShaderManager.cpp](ShaderManager.cpp) / [ShaderManager.h](ShaderManager.h), [ShaderLoaders.cpp](ShaderLoaders.cpp)
**Documentation:** [ShaderManager-Example-Usage.md](ShaderManager-Example-Usage.md)

`ShaderManager` is the centralised shader lifecycle system for all four renderer backends. It handles loading HLSL or GLSL source files from disk, compiling them to backend-specific bytecode or GPU objects, linking multi-stage programs, caching compiled results, gracefully recovering from compilation failures, hot-reloading modified shaders in Debug builds, and providing per-shader reference counting for safe unloading. A companion file, `ShaderLoaders.cpp`, contains the global scene-specific shader registration routines.

### 7.1 Why a Dedicated Shader Manager Is Needed

Each renderer backend handles shader compilation in a fundamentally different way:

- **DirectX 11/12** — HLSL source is compiled to bytecode (`.cso`) either ahead-of-time by `fxc.exe` or at runtime by `D3DCompileFromFile()`. The bytecode is then loaded into typed GPU objects (`ID3D11VertexShader`, `ID3D11PixelShader`, etc.) and an input layout is created from the vertex shader reflection data.
- **OpenGL** — GLSL source is compiled at runtime by the driver via `glCompileShader()`. Individual shader objects are linked into a `GLuint` program object by `glLinkProgram()`.
- **Vulkan** — GLSL source is compiled to SPIR-V binary (`std::vector<uint32_t>`) at runtime via `shaderc`, then wrapped in a `VkShaderModule`. A separate pipeline compilation step references the module.

Without a managing layer, every subsystem (models, FX, GUI) would need to implement its own compilation, error handling, and caching — producing duplicated, fragile, backend-specific code. `ShaderManager` isolates all of this behind a name-based API: callers ask for a `ShaderProgram` by name and receive a compiled, linked, ready-to-bind object regardless of which backend is active.

### 7.2 Core Data Structures

#### ShaderType — Pipeline Stage Enumeration

```cpp
enum class ShaderType : int {
    VERTEX_SHADER = 0,
    PIXEL_SHADER,
    GEOMETRY_SHADER,
    HULL_SHADER,                    // DX11/12 tessellation hull stage
    DOMAIN_SHADER,                  // DX11/12 tessellation domain stage
    COMPUTE_SHADER,
    TESSELLATION_CONTROL_SHADER,    // OpenGL equivalent of hull shader
    TESSELLATION_EVALUATION_SHADER, // OpenGL equivalent of domain shader
    UNKNOWN_SHADER
};
```

#### ShaderPlatform — Target Backend

```cpp
enum class ShaderPlatform : int {
    PLATFORM_DIRECTX11 = 0,
    PLATFORM_DIRECTX12,
    PLATFORM_OPENGL,
    PLATFORM_VULKAN,
    PLATFORM_AUTO_DETECT    // Inferred from the active renderer token at runtime
};
```

`PLATFORM_AUTO_DETECT` is the default. `DetectPlatformFromRenderer()` resolves this at `Initialize()` time by reading the `renderer->RenderType` field, so callers never need to specify the platform explicitly.

#### ShaderProfile — Compilation Settings

```cpp
struct ShaderProfile {
    std::string entryPoint;         // e.g. "VSMain", "PSMain", "main"
    std::string profileVersion;     // e.g. "vs_5_0", "ps_5_0", "330 core"
    std::vector<std::string> defines; // Preprocessor definitions injected at compile time
    bool optimized;                 // Enable compiler optimisation (default: true)
    bool debugInfo;                 // Embed debug symbols in bytecode (default: false)
};
```

The profile is optional — if not supplied, `ShaderManager` applies sensible defaults for the active platform (e.g. `vs_5_0` / `ps_5_0` for DX11).

#### ShaderResource — Per-Shader Container

Each loaded shader is stored as a `ShaderResource` in the `m_shaders` map. The structure holds:

- **Identity** — `name` (unique string key), `filePath`, `type`, `platform`, `profile`.
- **Backend-specific GPU handles** (conditionally compiled):
  - DX11/12: `ComPtr<ID3D11VertexShader>`, `ComPtr<ID3D11PixelShader>`, `ComPtr<ID3D11GeometryShader>`, `ComPtr<ID3D11HullShader>`, `ComPtr<ID3D11DomainShader>`, `ComPtr<ID3D11ComputeShader>`, `ComPtr<ID3DBlob> shaderBlob`, `ComPtr<ID3D11InputLayout> inputLayout`.
  - OpenGL: `GLuint openglShaderID`, `GLuint openglProgramID`.
  - Vulkan: `VkShaderModule vulkanShaderModule`, `std::vector<uint32_t> spirvBytecode`.
- **Status flags** — `isCompiled`, `isLoaded`, `compilationErrors` (string).
- **Hot-reload support** — `lastModified` (`std::chrono::system_clock::time_point`) stores the file's modification timestamp; checked against the current timestamp on each hot-reload poll.
- **Reference management** — `referenceCount` (number of models/passes currently using this shader), `isInUse` flag.

#### ShaderProgram — Multi-Stage Combination

A `ShaderProgram` groups named shader stages into a single bindable unit:

```cpp
struct ShaderProgram {
    std::string programName;
    std::string vertexShaderName;
    std::string pixelShaderName;
    std::string geometryShaderName;   // optional
    std::string hullShaderName;       // optional (DX)
    std::string domainShaderName;     // optional (DX)
    std::string computeShaderName;    // optional
    bool isLinked;
    std::string linkingErrors;
#if defined(__USE_OPENGL__)
    GLuint openglProgramID;           // linked GL program object
#endif
};
```

On DX11/12 there is no explicit link step — individual shader objects are bound separately via the device context. On OpenGL, `glLinkProgram()` is called during `CreateShaderProgram()` and the result stored in `openglProgramID`.

#### ShaderManagerStats — Performance Counters

`ShaderManagerStats` tracks `totalShadersLoaded`, `totalProgramsLinked`, `compilationFailures`, `linkingFailures`, `memoryUsage` (bytes), and `lastActivity` timestamp. Retrieved via `GetStatistics()` and printed via `PrintDebugInfo()`.

### 7.3 Shader Loading and Compilation Pipeline

The full path from disk to GPU object for a single shader:

1. **`LoadShader(name, filePath, type, profile)`** is called.
2. **`ReadShaderFile(filePath, outContent)`** reads the raw source string via `FileIO`.
3. **`ParseShaderProfile(source, profile)`** scans for in-source annotations (optional — callers may supply the profile directly).
4. The source and profile are written into a new `ShaderResource` and stored in `m_shaders[name]`.
5. The method routes to the backend-specific compiler:
   - **`CompileHLSL(shader)`** → calls `D3DCompileFromFile()` (or loads a pre-built `.cso` if the file extension is `.cso`). On success, stores the compiled `ID3DBlob` and then calls the typed creation method (`CompileD3D11VertexShader`, `CompileD3D11PixelShader`, etc.) which calls `ID3D11Device::CreateVertexShader()` / `CreatePixelShader()` etc. For vertex shaders, `CreateInputLayoutForShader()` reflects the bytecode to build the `ID3D11InputLayout`.
   - **`CompileGLSL(shader)`** → calls `glShaderSource()` + `glCompileShader()`. Queries the compile status via `glGetShaderiv(GL_COMPILE_STATUS)`. On failure, retrieves the error log via `glGetShaderInfoLog()`.
   - **`CompileSPIRV(shader)`** → calls `shaderc::Compiler::CompileGlslToSpv()`. Stores the resulting `std::vector<uint32_t>` as `spirvBytecode`. Then calls `CreateVulkanShaderModule()` which wraps it in a `VkShaderModule` via `vkCreateShaderModule()`.
6. On any compilation error, `HandleCompilationError()` is called (see section 7.4).
7. `m_stats.totalShadersLoaded` is incremented on success.

**Loading from a string** (`LoadShaderFromString`) bypasses step 2 and feeds the provided source directly into step 3. Used for inline shaders (e.g. the error fallback shader itself).

### 7.4 Shader Program Linking

After individual stages are compiled, they are combined into a named `ShaderProgram` via `CreateShaderProgram(programName, vertexName, pixelName, ...)`:

- The method looks up each named `ShaderResource` from `m_shaders`.
- **DX11/12**: no explicit link step — the program simply records the constituent stage names. At bind time (`UseShaderProgram`), the device context receives `VSSetShader()`, `PSSetShader()`, `IASetInputLayout()` calls.
- **OpenGL**: `glCreateProgram()` → `glAttachShader()` for each stage → `glLinkProgram()`. Link errors are retrieved via `glGetProgramInfoLog()`. `DiagnoseShaderLinkageErrors()` provides additional context for common failures (unresolved uniforms, missing varyings).
- The linked `ShaderProgram` is stored in `m_programs[programName]`.

### 7.5 Error Handling — Colour-Coded Fallback Shader

If a shader fails to compile or a program fails to link:

1. `HandleCompilationError()` / `HandleLinkingError()` receives the error string.
2. The full error is routed to `debug.logLevelMessage(LOG_ERROR, ...)` — it appears in the debug output and the on-screen diagnostic log.
3. `m_stats.compilationFailures` is incremented.
4. A **colour-coded fallback shader** (solid magenta or another distinctive colour not used by correct content) is substituted for the failed shader, so:
   - The application keeps running — no crash.
   - The broken model or FX renders in an immediately obvious error colour.
   - The developer can read the error in the debug overlay without needing to attach a debugger.

The fallback shader is compiled from an inline source string via `LoadShaderFromString()` and reused for all failure cases in the current session.

### 7.6 Hot-Reloading (Debug Builds)

Hot-reloading allows shader source files to be edited on disk while the engine is running, with the changes taking effect without restarting:

1. `EnableHotReloading(true)` is called during `Initialize()` in Debug builds.
2. `CheckForShaderFileChanges()` is called periodically (from the loader thread or a timer callback). For each `ShaderResource` with `isCompiled = true`, it calls `GetFileModificationTime(shader.filePath)` and compares against `shader.lastModified`.
3. If the timestamp is newer, `ReloadShader(name)` is called: the existing GPU object is released, the file is re-read, and `CompileHLSL` / `CompileGLSL` / `CompileSPIRV` is invoked again.
4. On success, `UpdateShaderFileTimestamp(shader)` writes the new timestamp.
5. The shader lock (`AcquireShaderLock`) is held for the duration of the reload to prevent the render thread from binding a half-compiled object.

Hot-reloading is disabled in Release builds via `m_hotReloadingEnabled = false`.

### 7.7 Thread Safety

`ShaderManager` uses the engine's `ThreadManager` / `ThreadLockHelper` system:

- At `Initialize()`, a named lock is registered: `m_lockName` is unique to the shader manager instance.
- `AcquireShaderLock(timeoutMs = 2000)` acquires the lock via `ThreadManager` with a 2-second timeout. If the lock cannot be acquired within the timeout, a `LOG_WARNING` is emitted to flag a potential deadlock.
- `ReleaseShaderLock()` releases it.
- All public methods that read or write `m_shaders` or `m_programs` acquire the lock first. This allows the render thread to call `GetShader()` and the loader thread to call `ReloadShader()` concurrently without data races.

### 7.8 Integration with Engine Subsystems

| Method | What it does |
| --- | --- |
| `BindShaderToModel(programName, model)` | Associates a named program with a `Model` object so `model->Draw()` automatically binds the correct shaders |
| `SetupLightingShaders(lightManager)` | Populates the lighting uniform bindings in all loaded programs that reference the lighting constant buffer (`b1` / `b3`) |
| `LoadSceneShaders(sceneManager)` | Loads the shader set required for a specific `SceneType` as declared in `SceneShaderManager` |
| `UseShaderProgram(programName)` | Binds the named program to the active renderer pipeline; caches `m_currentProgramName` to skip redundant re-binds |
| `UnbindShaderProgram()` | Clears the bound program; used between render passes |

#### SceneShaderManager — Scene-to-Shader Mapping

`ShaderLoaders.cpp` defines a helper class `SceneShaderManager` that maps each `SceneType` to the list of shader names it requires:

```cpp
m_sceneShaders[SCENE_GAMEPLAY] = { "ModelVertex", "ModelPixel" };
```

`LoadSceneShaders(sceneManager)` reads the active scene type, looks up the required shader list, and calls `LoadShader()` for any that are not already in the cache.

### 7.9 Shader File Naming Convention

All shader source files live in `Assets/Shaders/`. The naming convention is:

| File | Registered Name | Stage |
| --- | --- | --- |
| `ModelVertex.hlsl` / `ModelVertex.glsl` | `"ModelVertex"` | Vertex shader — transforms geometry, outputs clip-space positions, normals, UVs, tangents |
| `ModelPixel.hlsl` / `ModelPixel.glsl` | `"ModelPixel"` | Pixel/fragment shader — PBR lighting, texture sampling, shadow attenuation |
| `DefaultVertex.hlsl` | `"DefaultVertex"` | Fallback vertex shader for un-textured geometry |
| `DefaultPixel.hlsl` | `"DefaultPixel"` | Fallback pixel shader — solid colour output |

The engine's master shader list in `Includes.h` declares the minimum required shaders for the model pipeline:

```cpp
const std::vector<std::string> MyShaders = { "ModelVertex", "ModelPixel" };
```

Additional shaders (fade effects, starfield, particles, GUI) are registered by their respective subsystems when those systems initialise.

### 7.10 Statistics and Diagnostics

- **`GetStatistics()`** returns a `ShaderManagerStats` snapshot: total loaded shaders, linked programs, compilation and linking failure counts, estimated GPU memory usage, and timestamp of last activity.
- **`PrintDebugInfo()`** formats the statistics as a human-readable block and routes it to the `Debug` system's console output.
- **`ValidateAllShaders()`** iterates every loaded `ShaderResource` and confirms it has a valid GPU handle (`isCompiled && isLoaded`). Any invalid entry is logged at `LOG_WARNING`. Useful as a diagnostic step after scene changes or renderer re-initialisation.

[Back to Table of Contents](#table-of-contents)

---

## 8. Camera System

**Source files:** `DXCamera.cpp/.h`, `VulkanCamera.cpp/.h`, `OpenGLCamera.cpp/.h`  
**Documentation:** [DXCamera-Example-Usage.md](DXCamera-Example-Usage.md)

The Camera system provides a full 3D camera with smooth jump animation, continuous orbital rotation, history-based navigation, free-look mouse input, and robust state preservation across window resizes — all integrated safely with the multi-threaded render pipeline.

---

### 8.1 Camera Backends

CPGE maintains one Camera class per rendering API family:

| Class | Source Files | Used By |
| --- | --- | --- |
| `Camera` | `DXCamera.cpp/.h` | DirectX 11, DirectX 12 |
| `Camera` | `VulkanCamera.cpp/.h` | Vulkan |
| `Camera` | `OpenGLCamera.cpp/.h` | OpenGL |

Each variant produces matrices in the format expected by its respective shader binding convention. All three expose an identical public API so that game code never needs to branch on the active renderer.

The camera instance is held as a public member of the renderer (`renderer->myCamera`) and accessed engine-wide through that reference. The `SceneManager`, `FXManager`, `GUIManager`, and input handlers all operate on the same camera instance through the renderer pointer.

---

### 8.2 Core Camera State

The `Camera` class maintains the following primary state fields:

| Field | Type | Purpose |
| --- | --- | --- |
| `position` | `XMFLOAT3` | World-space position of the camera eye |
| `target` | `XMFLOAT3` | World-space point the camera is looking at |
| `up` | `XMFLOAT3` | Camera up vector (normally `(0, 1, 0)`) |
| `forward` | `XMFLOAT3` | Computed forward direction vector (derived from target − position) |
| `m_yaw` | `float` | Horizontal rotation angle in radians |
| `m_pitch` | `float` | Vertical rotation angle in radians (clamped by `minPitch` / `maxPitch`) |
| `viewMatrix` | `XMMATRIX` | Left-handed look-at view matrix, recomputed by `UpdateViewMatrix()` |
| `projectionMatrix` | `XMMATRIX` | Perspective projection matrix, recomputed by `UpdateProjectionMatrix()` |
| `worldMatrix` | `XMMATRIX` | Camera-to-world transform (inverse view, used for skybox and FX rendering) |
| `bCameraJumped` | `bool` | Set by `ParseFBXCameras()` when an FBX-embedded camera is applied; the loader thread checks this flag to skip `SetupDefaultCamera()` so the imported camera position is preserved |

All of `position`, `target`, `up`, and `forward` are in **left-handed, Y-up world space** — matching the DirectX and Vulkan (Windows) convention. The OpenGL variant applies the necessary coordinate conversion when building the view matrix.

---

### 8.3 View and Projection Matrices

The camera produces two matrices each frame:

**View matrix** — computed by `UpdateViewMatrix()` using a left-handed look-at formulation:

```cpp
viewMatrix = XMMatrixLookAtLH(
    XMLoadFloat3(&position),   // eye position
    XMLoadFloat3(&target),     // look-at point
    XMLoadFloat3(&up)          // up vector
);
```

**Projection matrix** — computed by `UpdateProjectionMatrix()` from the field-of-view angle (read from `GameConfig.cfg` as `fieldOfView`), the current aspect ratio (updated in `UpdateResolution()`), near plane, and far plane:

```cpp
projectionMatrix = XMMatrixPerspectiveFovLH(
    m_fieldOfView,    // vertical FOV in radians
    m_aspectRatio,    // width / height
    m_nearPlane,      // near clipping plane
    m_farPlane        // far clipping plane
);
```

Both matrices are uploaded to the GPU's constant buffer at slot `b0` every frame, where the vertex shader computes `clip_pos = proj × view × world × local_pos`.

The `fieldOfView`, `nearPlane`, and `farPlane` values can all be updated at runtime via `SetFieldOfView()`, `SetNearFarPlanes()`, and `SetNearFar()` — the projection matrix is recomputed automatically.

---

### 8.4 Movement API

Basic camera movement is provided by six direction functions, each translating the camera's position along the specified world-space axis:

```cpp
camera.MoveUp(float distance);
camera.MoveDown(float distance);
camera.MoveRight(float distance);
camera.MoveLeft(float distance);
camera.MoveIn(float distance);      // Forward along the look direction
camera.MoveOut(float distance);     // Backward along the look direction
```

These functions update `position` and (if `bFocusOnTarget` is active) adjust `target` to keep the look-at direction stable. They are called directly by the `Joystick` class each frame when the user navigates in 3D mode.

`SetPosition(x, y, z)` performs an immediate non-animated relocation of the camera to a new world position and calls `UpdateViewMatrix()` synchronously.

---

### 8.5 JumpTo — Smooth Positional Animation

The camera's most-used feature is the `JumpTo()` and `JumpToWithYawPitch()` API:

```cpp
// Move camera smoothly to world position (x, y, z) at speed 1–5.
// If FocusOnTarget is true, keep looking at the current target throughout.
camera.JumpTo(float x, float y, float z, int speed, bool FocusOnTarget);

// As above, but also smoothly interpolates yaw and pitch to the specified angles.
camera.JumpToWithYawPitch(float x, float y, float z, float newYaw, float newPitch,
                          int speed, bool FocusOnTarget);
```

The `speed` parameter (1–5) controls the animation curve:
- **Speed 1** — slow cinematic arc.
- **Speed 2–3** — moderate game-speed camera transitions.
- **Speed 4–5** — fast snap-like jumps, still with a brief smooth arc.

Internally, `CalculateSmoothTravelPath()` generates a series of `XMFLOAT3` waypoints along a smooth interpolated path between the start and end positions. Each frame, `UpdateJumpAnimation()` is called by the render loop:

1. The current path index is advanced based on elapsed time and the speed curve (`CalculateJumpAnimationSpeed(progress, speed)` returns an ease-in/ease-out multiplier).
2. `position` is set to the next waypoint.
3. If `FocusOnTarget` is true, `target` is held fixed at `m_originalTarget`; otherwise it tracks the movement direction.
4. `UpdateViewMatrix()` is called to rebuild the view matrix for this frame.
5. When the final waypoint is reached, `m_isJumping` is cleared and a `CameraJumpHistoryEntry` is added to `m_jumpHistory`.

During an active jump, `IsJumping()` returns `true`. A jump can be cancelled at any time via `CancelJump()`, which immediately sets the camera to its current interpolated position and clears the animation state. `GetJumpProgress()` returns the completion fraction (`0.0–1.0`) for UI purposes.

---

### 8.6 Jump History

Every completed `JumpTo()` call records a `CameraJumpHistoryEntry` in a ring buffer (`m_jumpHistory`, capacity 10):

```cpp
struct CameraJumpHistoryEntry {
    XMFLOAT3 startPosition;              // Position before the jump
    XMFLOAT3 endPosition;                // Position after the jump
    std::vector<XMFLOAT3> travelPath;    // The smooth waypoint path taken
    float totalDistance;                 // Total travel distance
    int speed;                           // Speed setting used
    bool focusOnTarget;                  // Whether focus was maintained
    XMFLOAT3 originalTarget;             // The look-at target during the jump
    std::chrono::system_clock::time_point timestamp;  // When the jump occurred
};
```

`JumpBackHistory(int numOfJumps)` steps the camera back through history by the specified number of entries, replaying the jump in reverse. This enables a "fly back along your path" feature for exploration scenarios. History entries from a forward-jump are pruned when stepping back to prevent orphaned entries (`RemoveForwardHistoryEntries(fromIndex)`).

`GetJumpHistoryCount()` returns the number of recorded entries. `ClearJumpHistory()` empties the ring buffer. `GetJumpHistory()` provides read-only access to the full entry vector for debugging or UI display.

---

### 8.7 Orbital Rotation

The camera can orbit the current `target` point continuously:

```cpp
// Begin rotating around target on the specified axes at the current rotation speed.
camera.MoveAroundTarget(bool x, bool y, bool z, bool continuous = true);

// Same, but with an explicit speed in degrees per second.
camera.MoveAroundTarget(bool x, bool y, bool z, float rotationSpeed, bool continuous = true);

// Control the active rotation:
camera.StopRotating();
camera.PauseRotation();
camera.ResumeRotation();
camera.SetRotationSpeed(float degreesPerSecond);
```

When `continuous = true`, `UpdateContinuousRotation()` is called each frame from the render loop. It accumulates rotation angles in `m_currentRotationX/Y/Z` (degrees), calls `CalculateRotationPosition()` to compute the new camera position on the orbital sphere, and calls `UpdateViewMatrix()` to rebuild the view.

For non-continuous rotation (e.g. rotate exactly 180° and stop), `m_targetRotationX/Y/Z` is set and rotation halts automatically when the target angle is reached.

Status queries:

| Method | Returns |
| --- | --- |
| `IsRotatingAroundTarget()` | `true` if an orbital rotation is active |
| `IsRotationPaused()` | `true` if rotation has been paused but not stopped |
| `GetRotationProgress()` | Completion fraction (`0.0–1.0`) for non-continuous rotation |
| `GetCurrentRotationAngles()` | Accumulated X/Y/Z rotation angles as `XMFLOAT3` |
| `GetRotationSpeeds()` | Current per-axis rotation speeds as `XMFLOAT3` |

One-call wrappers for common rotations:

```cpp
camera.RotateX(float degrees, int speed, bool FocusOnTarget = true);
camera.RotateY(float degrees, int speed, bool FocusOnTarget = true);
camera.RotateZ(float degrees, int speed, bool FocusOnTarget = true);
camera.RotateXYZ(float xDeg, float yDeg, float zDeg, int speed, bool FocusOnTarget = true);
camera.RotateToOppositeSide(int speed = 2);  // Exactly 180 degrees Y rotation
```

---

### 8.8 Mouse and Joystick Integration

**Mouse free-look** — `UpdateCameraFromMouseMovement(float mouseDeltaX, float mouseDeltaY, float sensitivity)` updates yaw and pitch from mouse delta movement, calls `CalculateDirectionVectors()` to rebuild the forward, right, and up vectors, and calls `UpdateViewMatrix()`. Pitch is clamped to `[minPitch, maxPitch]` (configured in `GameConfig.cfg`) to prevent gimbal flip at vertical extremes.

`CalculateDirectionVectorsFromMouseDelta()` exposes the intermediate calculation for callers that need the new direction vectors without immediately applying them to the camera state. `UpdateDirectionVectors()` applies pre-computed forward/right/up vectors directly.

**Joystick** — the `Joystick` class calls `MoveIn()`, `MoveOut()`, `MoveLeft()`, `MoveRight()`, `MoveUp()`, `MoveDown()`, and `SetYawPitch()` in response to thumbstick and D-pad input. The camera class has no direct dependency on `Joystick`; the input handler drives it through the public movement API.

**Yaw/pitch synchronisation** — `SetYawPitchFromForward()` extracts yaw and pitch from the current `forward` vector via `UpdateYawPitchFromDirection()`. This is called after `SetPosition()` + `SetTarget()` to synchronise `m_yaw` / `m_pitch` with the new look direction, ensuring that subsequent mouse or joystick deltas are applied relative to the correct orientation.

`DeterminePrimaryLookDirection()` returns a char (`'N'`, `'S'`, `'E'`, `'W'`, `'U'`, `'D'`) identifying the dominant world-axis the camera is currently facing — used by the in-game diagnostic overlay to annotate camera state.

---

### 8.9 Resize State Preservation

When the window is resized, the camera's current state must be saved before GPU resource teardown and restored afterward to prevent a momentary reset:

```cpp
camera.SaveCameraStateForResize();       // Saves position, target, up, yaw, pitch, FOV, near, far
camera.RestoreCameraStateAfterResize();  // Restores from saved state and rebuilds both matrices
```

`SaveCameraStateForResize()` is called at the start of the resize handler before any GPU resources are released. `RestoreCameraStateAfterResize()` is called after the new swap chain, render target view, and depth-stencil view are fully set up. The saved state lives in the file-level `static CameraResizeState savedCameraState` (initially `isValid = false`), preventing a spurious restore before any resize has occurred.

`UpdateResolution(uint32_t newWidth, uint32_t newHeight, float newAspectRatio)` is called as part of the resize path to update `m_aspectRatio` and rebuild the projection matrix for the new viewport dimensions.

[Back to Table of Contents](#table-of-contents)

---

## 9. Scene Management System

**Source files:** `SceneManager.cpp/.h`  
**Documentation:** [SceneManager-Example-Usage.md](SceneManager-Example-Usage.md)

`SceneManager` is the engine's high-level world organiser. It defines what is visible in the game world at any given moment by loading, caching, and transitioning between scenes described by GLTF 2.0, GLB, or FBX asset files. It owns the engine's model budget, all animation state, and all scene-level camera and light data.

---

### 9.1 Scene Type Hierarchy

Every possible game state maps to a `SceneType` enum value. The active scene type drives which 3D file is loaded, which scripts are active, and which rendering configuration (background, lighting, FX) is in use:

| Enum | Purpose |
| --- | --- |
| `SCENE_NONE` | No scene loaded — engine is in pre-initialisation state |
| `SCENE_INITIALISE` | Engine startup scene — subsystem init and first-run checks |
| `SCENE_GAMETITLE` | Game title / main menu scene |
| `SCENE_INTRO` | Story / lore introduction scene |
| `SCENE_INTRO_MOVIE` | Full-screen video cutscene (routes to `MoviePlayer`) |
| `SCENE_GAMEPLAY` | Primary gameplay world |
| `SCENE_GAMEOVER` | End-of-run game over screen |
| `SCENE_CREDITS` | Credits roll scene |
| `SCENE_HIGHSCORES` | High score leaderboard scene |
| `SCENE_EDITOR` | In-engine level editor (when editor features are compiled in) |
| `SCENE_LOAD_MP3` | Standalone MP3 streaming / music player scene |
| `SCENE_EXPERIMENT` *(Debug only)* | Sandbox for in-development feature testing; stripped from Release builds |

`SetGotoScene(SceneType)` queues a transition to the specified scene. `GetGotoScene()` queries the pending destination. `InitiateScene()` is called by the IO Loader Thread to execute the transition.

---

### 9.2 Scene Model Budget

```cpp
constexpr int MAX_SCENE_MODELS = MAX_MODELS;  // 2048
Model scene_models[MAX_SCENE_MODELS];
```

The engine maintains a fixed-capacity `scene_models[2048]` array. Every 3D object visible in the current scene occupies one slot. This fixed budget means no heap allocation is ever performed while adding models to the scene — all memory is committed at startup. Slots are cleared via `CleanUp()` when the scene changes.

The `bLoadedFromCache` flag is set `true` when a fast-path cache restore was used. Callers that detect this flag must **not** clear `models[]` (the global pre-parsed geometry store) because the cache path bypasses the full 3D file parse and the GPU-ready geometry is already resident.

---

### 9.3 Scene File Parsing — Auto-Detection

CPGE supports three 3D scene formats, selected automatically by `ParseSceneAutoDetect()`:

```cpp
// Accepts .gltf, .glb, and .fbx; auto-detects format from extension and binary magic.
bool SceneManager::ParseSceneAutoDetect(const std::wstring& sceneFile);
```

The detection logic:

1. The file extension is checked first (`.glb`, `.gltf`, `.fbx`).
2. For `.glb` vs. `.gltf` ambiguity, the first 4 bytes of the file are read — GLB files begin with the magic value `0x46546C67` (`glTF`).
3. The detected exporter is stored in `m_lastDetectedExporter` (accessible via `GetLastDetectedExporter()`), and a `LOG_INFO` message identifies the format.
4. The corresponding parser (`ParseGLTFScene`, `ParseGLBScene`, or `ParseFBXScene`) is called.

---

### 9.4 GLTF 2.0 Parser

CPGE includes a **completely in-house GLTF 2.0 parser** (no external importer library) that handles both text-format `.gltf` files and binary-embedded `.glb` files.

The parser uses **`nlohmann/json`** (the engine's sole permitted external library) to deserialise the JSON document from either the `.gltf` file directly or from the embedded JSON chunk in a `.glb` binary container. The binary buffer (`.bin` for `.gltf`, or the embedded `BIN` chunk for `.glb`) is held in `gltfBinaryData` during the parse pass.

#### Mesh Primitives

GLTF nodes may contain meshes with multiple primitives, each referencing a separate material. The parser calls `LoadGLTFMeshPrimitives(meshIndex, doc, model, primitiveFilter)` for each mesh node:

- **Single primitive** — produces one `Model` entry in `scene_models[]`.
- **Multiple primitives** — the first primitive is loaded as the primary model with the node's world TRS. Every subsequent primitive receives `iParentModelID = firstPrimIndex` and `gltfNodeIndex = -1` with an identity TRS, so the GLTF animation system drives all primitives from the parent's animated matrix. This is the required pattern for multi-section meshes such as a player ship with separate engine and hull geometry.

The node hierarchy is traversed recursively via `ParseGLTFNodeRecursive()` / `ParseGLBNodeRecursive()`, which carry the accumulated `parentTransform` matrix down through every level so that each child's local TRS is pre-multiplied into world space.

#### Materials and Textures

`ParseMaterialsFromGLTF()` reads all `materials[]` entries from the GLTF document, populating `Material` structs for each. Material properties include:

- PBR metallic-roughness: `baseColorFactor`, `metallicFactor`, `roughnessFactor`.
- Emissive: `emissiveFactor` and the `KHR_materials_emissive_strength` extension.
- Alpha: `alphaMode` (`OPAQUE`, `MASK`, `BLEND`), `alphaCutoff`.
- Double-sided flag.
- Advanced extensions: `KHR_materials_clearcoat`, `KHR_materials_ior`, `KHR_materials_specular`, `KHR_materials_sheen`.

Textures are loaded via `LoadGLTFImage()`, which resolves each image from either a URI file reference (`./textures/albedo.png`) or an embedded `bufferView` in the GLB binary blob.

`KHR_texture_transform` UV offset, rotation, and scale data is read from each texture reference and **baked into the vertex UV coordinates** during mesh parsing — no shader variant or additional uniform is required at runtime.

`BindGLTFMaterialTexturesToModel()` applies the loaded `Material` to the target `ModelInfo`, populating all 9 texture slot handles and the PBR material scalar properties. The Vulkan-specific material UBO binding (`UploadFBXMaterialToVulkanModel()`) is handled separately after the common bind step.

#### Lights

`ParseGLTFLights()` reads the `KHR_lights_punctual` extension from the GLTF document. Point, directional, and spot lights defined in the scene file are imported and registered with the `LightsManager`, making them immediately available to the render pipeline under their scene names.

#### Cameras

`ParseGLTFCamera()` reads GLTF-defined perspective cameras and applies them to the engine's `Camera` instance. The `bGltfCameraParsed` flag is set when a GLTF camera was found and applied; the loader thread checks this to determine whether to run the default camera setup or preserve the imported position.

#### Animations

GLTF animation data (channels targeting node translation, rotation, and scale across time) is extracted and handed off to the `GLTFAnimator` instance (`gltfAnimator`) for per-frame evaluation. `bAnimationsLoaded` is set `true` when at least one animation was successfully parsed. `UpdateSceneAnimations(float deltaTime)` is called from the render loop to advance all active animations each frame.

#### Exporter Detection

`DetectGLTFExporter()` reads the GLTF `asset.generator` field and records the DCC tool name in `m_lastDetectedExporter` (e.g. `"Blender 4.1"`, `"Maya 2025"`, `"Sketchfab"`). The `isSketchfab` flag enables special-case handling for Sketchfab's coordinate convention when that exporter is detected.

---

### 9.5 FBX Parser

`ParseFBXScene()` invokes the in-house FBX parser (`FBXImporter m_fbxImporter`) to handle binary or ASCII FBX 7.x files from Maya, 3ds Max, and compatible DCC tools. The FBX parser:

- Extracts mesh geometry (vertices, normals, UVs, tangents) and populates `ModelInfo`.
- Reads material definitions and texture paths, building `Material` structs compatible with the engine's 9-slot texture layout.
- Bakes UV transforms (translation, scaling, rotation read from FBX layer element data) into vertex UV coordinates.
- Extracts camera definitions (see section 9.8).
- Extracts light definitions and registers them with `LightsManager`.

The common `ParseSceneAutoDetect()` entry point routes `.fbx` files to this path automatically.

---

### 9.6 Geometry Cache (`cache.dat`)

After a scene's 3D file is parsed for the first time, the resulting geometry is serialised to `cache.dat` via `SaveCache()`. On subsequent runs, `LoadCache()` restores it, bypassing the JSON or FBX parse step entirely:

```cpp
bool SceneManager::SaveCache(const std::string& filepath);   // Serialises vertex/index/material data
bool SceneManager::LoadCache(const std::string& filepath);   // Restores and sets bLoadedFromCache=true
```

Each model entry is stored as a `SceneModelStateBinary` record:

```cpp
struct SceneModelStateBinary {
    int32_t ID;
    wchar_t name[64];
    float position[3];
    float rotation[3];
    float scale[3];
};
```

**Critical cache-restore requirement:** When models are restored from `cache.dat`, the material/texture binding step that normally runs inside the full GLTF parse loop must be explicitly re-executed. The `SceneManager` calls the appropriate refresh function immediately after restoration:

- **DX12** — `RefreshDX12Textures()` re-uploads SRV descriptors into the CBV/SRV/UAV heap. Without this, the descriptor table points to empty slots and models render grey.
- **OpenGL** — `RefreshOpenGLTextures()` rebuilds the `textureIDs` / `normalMapIDs` lists from the parsed `m_materials` set. Without this, `textureIDs` stays empty and models render untextured.

---

### 9.7 Scene State Persistence

Beyond the geometry cache, CPGE supports saving and restoring the full scene state (model positions, rotations, scales) at arbitrary points during gameplay:

```cpp
bool SceneManager::SaveSceneState(const std::wstring& path);
bool SceneManager::LoadSceneState(const std::wstring& path);
```

This writes and reads binary `SceneModelStateBinary` records for each active model in `scene_models[]`. Use cases include mid-session state saves, editor undo/redo stacks, and multi-scene persistent object placement.

---

### 9.8 Camera Import from FBX

FBX files authored in Blender, Maya, or 3ds Max may embed named camera objects. `ParseFBXCameras()` extracts all camera definitions from the FBX scene, converts them from FBX's right-handed Y-up coordinate system to the engine's left-handed Y-up system, and stores them in `m_fbxCameras`:

```cpp
struct ParsedFBXCamera {
    std::wstring name;
    XMFLOAT3     position  = { 0.0f, 0.0f, -10.0f };  // Camera eye in engine space
    XMFLOAT3     target    = { 0.0f, 0.0f,   0.0f };  // Look-at point in engine space
    XMFLOAT3     up        = { 0.0f, 1.0f,   0.0f };  // Camera up vector
    float        fovYDeg   = 60.0f;                   // Vertical FOV in degrees
    float        nearPlane = 0.1f;
    float        farPlane  = 10000.0f;
};
```

After parsing, `GotoCamera()` navigates to any named camera:

```cpp
// AnimateTowards=false: instant jump (position and orientation applied immediately).
// AnimateTowards=true: camera.JumpTo() is called with the FBX camera's position.
bool SceneManager::GotoCamera(const std::wstring& cameraName, bool AnimateTowards);
```

The `Camera::bCameraJumped` flag is set `true` when an FBX camera is applied. The IO Loader Thread checks this flag to skip `SetupDefaultCamera()` so the imported camera position survives the scene load completion sequence. `GetFBXCameras()` provides read-only access to the full parsed camera list for tooling and debug display.

---

### 9.9 Scene Transitions

Scene transitions follow a strict, ordered sequence to prevent GPU use-after-free on effects and model buffers:

1. **Fade out** — `fxManager.AddColorFadeEffect(...)` initiates a full-screen colour fade.
2. **Drain** — wait for the `bIsRendering` atomic to reach `false` on all active FX effects.
3. **Stop effects** — `StopAllFX()` cleanly terminates all effects.
4. **Unload** — `CleanUp()` tears down current scene GPU resources and resets `scene_models[]`.
5. **Load next scene** — the IO Loader Thread calls `ParseSceneAutoDetect()` or restores from `cache.dat`.
6. **Restore FX** — `RestoreFXAfterScene()` reinstates persistent effects (e.g. continuous starfield) once the new scene is ready.
7. **Fade in** — a second `AddColorFadeEffect(...)` fades up from black.

The `bSceneSwitching` flag is set for the duration of this sequence to prevent the render thread from drawing the old scene while it is being torn down.

---

### 9.10 Auto-Framing and Scene Utilities

`AutoFrameSceneToCamera()` automatically positions the camera to frame all visible models within the configured field of view:

```cpp
// Computes the bounding sphere of all active models in scene_models[],
// then positions the camera at the distance required to fit the sphere
// in the FOV with the given padding factor.
void SceneManager::AutoFrameSceneToCamera(
    float fovYRadians = XMConvertToRadians(60.0f),
    float padding = 1.2f);
```

This is used for developer diagnostics (F key in Debug builds), automated scene previews, and as a fallback when no FBX/GLTF camera is embedded in the scene file.

`FindParentModelID(const std::wstring& modelName)` retrieves the parent model's ID from a model name string — used during multi-primitive assembly and animation channel resolution.

`DiagnoseGLBParsing()` is a debug-build tool that runs a diagnostic pass over a GLB file and logs structural information about its chunks, mesh count, node hierarchy, and material layout — useful when investigating import issues with a new asset.

[Back to Table of Contents](#table-of-contents)

---

## 10. 3D Model System

**Source files:** `Models.cpp/.h`, `DX12Models.cpp/.h`, `OpenGLModels.cpp/.h`, `VulkanModels.cpp/.h`  
**Documentation:** [Model-Example-Usage.md](Model-Example-Usage.md)

The Model system is the engine's 3D geometry substrate. Every renderable 3D object in CPGE — regardless of source format or rendering backend — is represented as a `ModelInfo` data record owned by a `Model` instance. The Model subsystem owns the full lifecycle of every 3D object: parsing raw geometry, uploading it to GPU buffers, binding PBR material resources, updating per-frame constant buffers, and tearing everything down cleanly on scene change.

---

### 10.1 The Model Budget

```cpp
const int MAX_MODELS = 2048;
```

`MAX_MODELS` is the hard cap on unique 3D model records the engine can hold in memory at any one time. The global `models[]` array and `SceneManager::scene_models[]` are both sized at 2048 slots. Every slot is committed at startup — no allocation occurs during scene loading or object instantiation. The 2048-slot budget covers complex multi-primitive scenes (a GLTF with 20 multi-primitive meshes of 5 sections each occupies 100 slots) with room to spare for typical game world sizes.

---

### 10.2 The Vertex Structure

All geometry in CPGE uses the `Vertex` struct as the atomic unit:

```cpp
// DX11 / DX12 (DirectXMath-based):
struct Vertex {
    XMFLOAT3 position  = { 0.0f, 0.0f, 0.0f };   // Local-space XYZ position
    XMFLOAT3 normal    = { 0.0f, 0.0f, 0.0f };   // Surface normal for lighting
    XMFLOAT2 texCoord  = { 0.0f, 0.0f };          // Primary UV (post-KHR_texture_transform bake)
    XMFLOAT3 tangent   = { 1.0f, 0.0f, 0.0f };   // Tangent XYZ for normal-map TBN matrix
    float    tangentW  = 1.0f;                    // GLTF handedness sign (+1 or -1) for bitangent
};

// OpenGL / Vulkan (portable float arrays):
struct Vertex {
    float position[3];
    float normal[3];
    float texCoord[2];
    float tangent[4] = {1.0f, 0.0f, 0.0f, 1.0f}; // xyz=tangent, w=handedness sign
};
```

The `tangentW` (or `tangent[3]`) sign field preserves the GLTF-specified handedness of the tangent frame. The fragment/pixel shader computes the bitangent as `cross(normal, tangent.xyz) * tangent.w` rather than storing it redundantly per vertex, keeping the vertex stride at 48 bytes for DX and 52 bytes for OpenGL/Vulkan (including the extra `w` element in the float4 tangent).

All `texCoord` values are **post-bake** — `KHR_texture_transform` UV transforms (and FBX UV transforms) are applied to vertex UV data at parse time. The GPU never needs to know about per-material UV transforms; the shader accesses the final UV directly.

The `Vertex` struct is used for both **static geometry** (read from the mesh file at load time and never modified) and **animation vertices** (`animationVertices` in `ModelInfo`), which receive skinned or morph-target positions each frame.

---

### 10.3 Animation Data Structures

Animation data extracted from GLTF 2.0 is stored in a hierarchy of structs within `ModelInfo`:

```
GLTFAnimation
  ├── std::vector<AnimationSampler>
  │     ├── std::vector<AnimationKeyframe>   // time + values (3 floats T/S, 4 floats R quaternion)
  │     ├── AnimationInterpolation           // LINEAR / STEP / CUBICSPLINE
  │     └── minTime / maxTime               // Clip time bounds in seconds
  └── std::vector<AnimationChannel>
        ├── samplerIndex                    // Index into this animation's samplers[]
        ├── targetNodeIndex                 // GLTF node index being animated
        └── targetPath                      // TRANSLATION / ROTATION / SCALE / WEIGHTS
```

Playback state is tracked in `AnimationInstance`:

```cpp
struct AnimationInstance {
    int   animationIndex;    // Index into the scene's GLTFAnimation array
    float currentTime;       // Current playback position in seconds
    float playbackSpeed;     // Multiplier (1.0 = normal, 0.5 = half speed)
    bool  isPlaying;
    bool  isLooping;
    int   parentModelID;     // The root model this animation drives
};
```

`ModelInfo::iAnimationIndex` stores the index of the active `AnimationInstance` for this model slot, linking it to its playback state. Models with `iAnimationIndex == -1` have no animation and are not evaluated by `UpdateSceneAnimations()`.

---

### 10.4 The Texture Class

`Texture` is a reference-counted (`std::shared_ptr<Texture>`) GPU texture resource wrapper. It abstracts the backend-specific handle behind a common interface:

```cpp
Texture tex;
tex.LoadFromFile(L"Assets/Textures/ship_diffuse.png");  // Decode PNG/JPEG via WIC
tex.LoadFromMemory(data, size);                          // Load from in-memory buffer (GLB embedded)
tex.CreateSolidColorTexture(4, 4, color);                // 4x4 solid placeholder
```

Backend-specific accessor methods:

| Backend | Accessor | Return Type |
| --- | --- | --- |
| DX11 / DX12 | `GetSRV()` | `ID3D11ShaderResourceView*` |
| DX12 (additional) | `GetDX12Resource()` | `ComPtr<ID3D12Resource>&` |
| OpenGL | `GetTextureID()` | `GLuint` |
| Vulkan | `GetImageView()` | `VkImageView` |

The DX12 path caches decoded pixel data in `m_dx12PixelCache` (a `std::vector<uint8_t>`) at load time, making the pixel data available when the default-heap GPU resource is created on the render thread. `ClearDX12Pixels()` releases the CPU-side copy after the GPU upload completes.

`Texture` objects are non-copyable (`Texture(const Texture&) = delete`) — they are always managed through `std::shared_ptr`. The underlying GPU resource is freed only when the last model referencing it is destroyed, preventing premature release of shared assets.

---

### 10.5 The Material Struct

`Material` is the CPU-side representation of a 3D model's surface appearance, covering the full PBR metallic-roughness workflow plus extended properties:

| Group | Key Fields |
| --- | --- |
| **Diffuse / base colour** | `Kd` (RGB factor), `diffuseTexture` (`t0`) |
| **Normal mapping** | `normalMap` (`t1`), `normalScale` |
| **PBR metallic-roughness** | `Metallic`, `Roughness`, `metallicMap` (`t2`), `roughnessMap` (`t3`) |
| **Ambient occlusion** | `aoMap` (`t4`) |
| **Environment / reflections** | *(via ModelInfo `useEnvironmentMap`; slot `t5`)* |
| **Gloss / smoothness** | `glossMap` (`t6`), relates to roughness as `roughness = 1 − gloss.r` |
| **Emissive** | `emissiveFactor` (RGB), `emissiveStrength`, `emissiveMap` (`t7`) |
| **Transparency** | `alphaMode` (`OPAQUE` / `MASK` / `BLEND`), `AlphaCutoff`, `dissolve` |
| **Double-sided** | `doubleSided` — skips backface culling for this material |
| **UV transform** | `uvTranslationU/V`, `uvScalingU/V`, `uvRotationDeg`, `uvWrapU/V` |
| **Extensions** | `clearcoatFactor`, `clearcoatRoughness`, `ior`, `specularFactor`, `sheenColorFactor`, `sheenRoughness` |

Each `Model` instance maintains an `std::unordered_map<std::string, Material>` keyed by material name. `BindGLTFMaterialTexturesToModel()` reads from this map and writes into the corresponding `ModelInfo` texture slot handles.

---

### 10.6 ModelInfo — The Central Data Record

`ModelInfo` is the flat, CPU-side data record for a single 3D model. It is the most data-dense structure in the engine — every piece of information about a 3D object except the `Model` class's housekeeping state lives here.

#### Identity and Hierarchy

| Field | Purpose |
| --- | --- |
| `ID` | Unique integer identifier for this model slot |
| `iParentModelID` | For multi-primitive nodes, the ID of the first primitive; -1 for root models |
| `gltfNodeIndex` | The GLTF node index; -1 for synthetic child primitives |
| `bIsTransformOnly` | True for GLTF empty/transform nodes that carry no geometry |
| `bIsTransformProxy` | True for proxy nodes that apply a parent transform without their own mesh |
| `name` | Model name from GLTF node name or FBX object name |
| `sourceSceneFile` | The GLTF/GLB/FBX path that produced this entry |
| `bGpuReady` | True once GPU buffers and SRVs are valid and ready to render |
| `cachedInstanceIndex` | The `scene_models[]` slot used when this was last instanced (for fast-path cache restore) |

#### Transform

All four renderers use the same transform field names (`position`, `scale`, `rotation`, `worldMatrix`, etc.). The type differs per token: `XMFLOAT3` / `XMMATRIX` on DX11, DX12, and Windows Vulkan; `float[3]` / `Matrix4x4` on OpenGL and non-Windows Vulkan. The `XMFLOAT3` type aliases to the engine's `Vector3` on non-Windows targets via `Includes.h`.

The **local TRS animation system** uses separate `baseLocal*` fields (static GLTF rest pose) and `animLocal*` fields (current frame output from `GLTFAnimator`) to build the final animated world matrix, so that game-code-driven world-position changes and GLTF animation can coexist on the same model without interfering.

#### Geometry and Animation

| Field | Purpose |
| --- | --- |
| `vertices` | CPU-side `std::vector<Vertex>` — cleared after GPU upload to free RAM |
| `indices` | CPU-side `std::vector<uint32_t>` index data — cleared after GPU upload |
| `animationVertices` | Per-frame skinned/morph vertex positions (maintained while animation is active) |
| `gltfBinaryBuffer` | Temporary storage for the `.bin` buffer during parse (cleared after mesh assembly) |
| `iAnimationIndex` | Index into the scene's `AnimationInstance` array; -1 = not animated |
| `fxActive / fxID` | Visual FX binding state for this model |

#### Textures, UV, and Lighting

| Field | Purpose |
| --- | --- |
| `textures` | Ordered `std::vector<std::shared_ptr<Texture>>` for the 9 PBR texture slots |
| `uvWrapU / uvWrapV` | Sampler wrap mode: 0 = REPEAT, 1 = CLAMP_TO_EDGE, 2 = MIRRORED_REPEAT |
| `localLights` | `std::vector<LightStruct>` for per-model light data; uploaded to constant buffer `b1` |

---

### 10.7 The Model Class

`Model` is the owner wrapper around `ModelInfo`. It holds lifecycle state and the complete operation API:

```cpp
class Model {
public:
    bool         m_isLoaded;             // Geometry has been parsed from the source file
    bool         bInitialized;           // GPU buffers are set up and ready to render
    bool         bIsDestroyed;           // Cleanup has been called; object is no longer usable
    float        m_animationTime;        // Current animation playback time for this model
    LightsManager lighting;              // Per-model light manager (feeds b1 light constant buffer)
    ModelInfo    m_modelInfo;            // All geometry, material, and transform data
    std::unordered_map<std::string, Material> m_materials;  // All material variants
    std::mutex   m_ModelMutex;           // Guards concurrent setup vs. render access
    std::atomic<bool> bIsSettingUpModel; // True while SetupModelForRendering() is in progress
};
```

#### Key Operations

| Method | Purpose |
| --- | --- |
| `LoadModel(filename, ID)` | Dispatches to the appropriate format parser (`LoadOBJ`, or routes via `SceneManager`) |
| `LoadOBJ(path)` | In-house Wavefront OBJ + MTL parser; populates `m_modelInfo.vertices`, `.indices`, `m_materials` |
| `SetupModelForRendering()` | Creates GPU buffers and binds shaders; called from the IO Loader Thread |
| `UpdateConstantBuffer()` | Uploads current transform matrices and material properties to the GPU constant buffer |
| `Render(deviceContext, deltaTime)` | Issues the per-frame draw call for DX11 |
| `RenderDX12(cmdList, dx12, deltaTime)` | Issues the per-frame draw call for DX12 via `ID3D12GraphicsCommandList` |
| `Render(deltaTime)` | Issues the per-frame draw call for OpenGL / Vulkan |
| `DestroyModel()` | Releases all GPU resources and marks the model as destroyed |
| `CopyFrom(other)` | Deep-copies `ModelInfo` geometry and material data for multi-instance support |
| `IsActive()` | Returns `m_isLoaded && bInitialized && !bIsDestroyed` — safe to render |
| `HasGeometry()` | Returns `!m_modelInfo.vertices.empty()` — safe to upload |

`SetupModelForRendering()` runs on the IO Loader Thread. It is protected by `m_ModelMutex` and the `bIsSettingUpModel` atomic to prevent the render thread from calling `Render()` before setup completes.

---

### 10.8 Backend-Specific GPU Resources

`ModelInfo` holds backend-specific GPU resource fields guarded by the renderer conditional compilation tokens:

**DX11 / DX12 (shared):**
- `ComPtr<ID3D11Buffer> vertexBuffer` — immutable vertex data, `D3D11_USAGE_DEFAULT`.
- `ComPtr<ID3D11Buffer> indexBuffer` — 32-bit index buffer.
- `ComPtr<ID3D11Buffer> constantBuffer` — per-model world/view/projection matrices (slot `b0`).
- `ComPtr<ID3D11Buffer> materialBuffer` — PBR material properties (slot `b4`).
- `ComPtr<ID3D11Buffer> lightConstantBuffer` — per-model lights array (slot `b1`).
- `std::vector<ComPtr<ID3D11ShaderResourceView>> textureSRVs` — SRV array for texture slots `t0`–`t8`.
- `ComPtr<ID3D11SamplerState> samplerState` — configures UV wrap mode from `uvWrapU/V`.

**DX12 additions** (inside `#if defined(__USE_DIRECTX_12__)`):
- `ComPtr<ID3D12Resource> d3d12VertexBuffer` — default-heap vertex buffer (GPU-local, upload-heap copy).
- `ComPtr<ID3D12Resource> d3d12IndexBuffer` — default-heap index buffer.
- `ComPtr<ID3D12Resource> d3d12ConstantBuffer` — persistently-mapped upload-heap CB for `b0`.
- `ComPtr<ID3D12Resource> d3d12LightBuffer` — upload-heap CB for `b1`.
- `ComPtr<ID3D12Resource> d3d12MaterialBuffer` — upload-heap CB for `b4`.
- `D3D12_GPU_DESCRIPTOR_HANDLE d3d12TextureGPUHandle` — descriptor table handle for texture SRVs in the renderer's CBV/SRV/UAV heap.
- `bool d3d12TexturesRegistered` — cleared by `RefreshDX12Textures()` to force SRV re-registration on the next draw call.

`RegisterDX12Textures(cmdList, dx12)` runs on the first draw call for a newly loaded model. It unwraps the DX11-on-12 SRVs into native `ID3D12Resource` objects, writes SRV descriptors into the pre-allocated heap slots, and records `COMMON → PIXEL_SHADER_RESOURCE` resource barriers on `cmdList`.

**OpenGL:**
- `GLuint VAO` — vertex array object capturing the attribute layout description.
- `GLuint VBO` — vertex buffer object.
- `GLuint EBO` — element (index) buffer object.
- `GLuint shaderProgram` — linked vertex + fragment program.
- `std::vector<GLuint> textureIDs` — per-material diffuse texture handles.
- `std::vector<GLuint> normalMapIDs` — per-material normal map handles.
- Individual `GLuint` handles for metallic (`metallicTexID`), roughness (`roughnessTexID`), AO (`aoTexID`), environment (`envTexID`), gloss (`glossTexID`), emissive (`emissiveTexID`), and shadow (`shadowTexID`) maps.

**Vulkan:**
- `VkBuffer vertexBuffer / indexBuffer` — device-local geometry buffers.
- `VkDeviceMemory vertexBufferMemory / indexBufferMemory` — backing device memory.
- `VkBuffer uniformBuffer` — transform UBO (set=0, binding=0): model/view/proj/camPos/scale.
- `VkBuffer materialUniformBuffer` — PBR material UBO (set=0, binding=1): Kd/Ka/metallic/roughness/emissive/flags.
- `VkBuffer shadowUniformBuffer` — shadow data UBO (set=0, binding=2): lightViewProj/bias/strength/flags.
- `VkDescriptorSet descriptorSet` — set=0 descriptor set binding the three UBOs.
- `VkDescriptorSet textureDescriptorSet` — set=1 descriptor set binding all texture samplers.

---

### 10.9 PBR Extension Methods

`Model` exposes a dedicated PBR surface extension API for loading advanced texture maps beyond the base diffuse and normal pair:

```cpp
model.LoadEnvironmentMap(L"Assets/Textures/env_cube.dds");  // Cube map for reflections (t5)
model.LoadMetallicMap(L"Assets/Textures/ship_metallic.png"); // Metallic map (t2)
model.LoadRoughnessMap(L"Assets/Textures/ship_roughness.png"); // Roughness map (t3)
model.LoadAOMap(L"Assets/Textures/ship_ao.png");              // Ambient occlusion map (t4)

model.SetPBRProperties(float metallic, float roughness, float reflectionStrength);
model.SetEnvironmentProperties(float intensity, XMFLOAT3 tint, float mipBias, float fresnel0);
model.UpdateEnvironmentBuffer();  // Uploads environment settings to the b5 constant buffer
```

Boolean flags in `ModelInfo` control which maps are active:

| Flag | Slot | Fallback when false |
| --- | --- | --- |
| `useDiffuseMap` | `t0` | Uses `Kd` scalar colour factor |
| `useMetallicMap` | `t2` | Uses `metallic` scalar factor |
| `useRoughnessMap` | `t3` | Uses `roughness` scalar factor |
| `useAOMap` | `t4` | Occlusion factor = 1.0 (no AO) |
| `useEnvironmentMap` | `t5` | No environment reflection |
| `useGlossMap` | `t6` | Uses `roughness` directly |
| `useEmissiveMap` | `t7` | Uses `emissiveFactor` scalar |

If a flag is `false`, the pixel shader uses the corresponding scalar factor for that channel, allowing assets without baked PBR maps to still receive physically-plausible shading without any shader branching overhead — the flag drives a `uint` in the material constant buffer that the shader reads as a multiplier.

`LoadFallbackTexture()` and `LoadFallbackNormalMap()` (private methods) create solid-colour placeholder textures on the GPU when a requested file is not found. These replace the missing-texture black render with a visible grey surface and a flat neutral normal, making missing-asset faults immediately diagnosable without crashing the application.

[Back to Table of Contents](#table-of-contents)

---

## 11. GLTF Animation System

**Source files:** `GLTFAnimator.cpp/.h`

The `GLTFAnimator` class interprets the keyframe animation data extracted by the SceneManager's GLTF parser and applies it to models every frame.

### Purpose

GLTF 2.0 animations are defined as a set of channels, each targeting a specific node property (translation, rotation, or scale) and referencing an accessor that provides an array of time-stamped keyframe values. The `GLTFAnimator` consumes this data and produces a world matrix for each animated node at any given time `t`.

### Interpolation Modes

CPGE supports all three GLTF-standard interpolation modes:

| Mode | Behaviour |
| --- | --- |
| `LINEAR` | Values are linearly interpolated between adjacent keyframes (LERP for translation/scale, SLERP for quaternion rotation). |
| `STEP` | Value holds constant at the previous keyframe until the next keyframe is reached — produces snapping transitions. |
| `CUBICSPLINE` | Uses GLTF cubic-spline tangent data for smooth, natural motion curves (Hermite interpolation). |

### Multi-Primitive Node Handling

When a GLTF node contains multiple mesh primitives, the first primitive receives the node's full TRS from the animation system. All subsequent primitives carry `iParentModelID = firstPrimIndex` and `gltfNodeIndex = -1` with an identity TRS, so the animation system recognises them as passengers and applies the parent's animated matrix rather than computing an independent transform for each.

### Matrix Convention

Animation matrices are computed in GLTF's right-handed Y-up coordinate system and then transformed to the engine's left-handed Y-up system at the point of upload to the GPU constant buffer. The axis swap is applied once at the boundary — not baked into the stored keyframe data — to keep the GLTF data canonical and re-usable.

### Ship Orientation

The GLTF exporter in Blender outputs ship (and other directional) models facing the correct direction when the export settings match the engine's expected orientation. No post-load rotation fixup is required for models authored with the standard Blender GLTF export settings.

[Back to Table of Contents](#table-of-contents)

---

## 12. FBX Importer

**Source files:** `FBXImport.cpp/.h`

The `FBXImporter` class is a ground-up, Autodesk-SDK-free parser for FBX 7.x scene files in both binary and ASCII encoding. It extracts geometry, materials, textures, lights, cameras, parent-child node hierarchies, and animation data into an in-memory `FBXScene` representation, ready for upload to any of the four rendering backends.

---

### 12.1 Design Goals

The Autodesk FBX SDK is a proprietary, heavyweight library that imposes strict licensing terms, ships as a large pre-built binary, and introduces a dependency the engine cannot control. The CPGE FBX importer was written entirely from scratch to:

- Eliminate any dependency on or requirement for the Autodesk SDK.
- Support the binary FBX 7.4 and 7.5 formats produced by Blender, Maya, and 3ds Max — the formats most commonly encountered in real production pipelines.
- Support ASCII FBX 7.x as a human-readable fallback.
- Produce output that is directly compatible with the existing engine model and animation data structures (`Model`, `ModelInfo`, `GLTFAnimation`), so FBX assets flow through the same GPU upload path as GLTF assets without any additional back-end code.

---

### 12.2 Format Detection and File Loading

`FBXImporter::LoadFile(filepath)` reads the entire file into memory in one call, then determines the format by inspecting the first 23 bytes:

```cpp
static const uint8_t kBinaryMagic[23] = {
    'K','a','y','d','a','r','a',' ','F','B','X',' ',
    'B','i','n','a','r','y',' ',' ','\x00','\x1a','\x00'
};
m_isBinary = (memcmp(data.data(), kBinaryMagic, 23) == 0);
```

If the magic matches, the binary parser runs. Otherwise, the file is treated as UTF-8 text and the ASCII parser runs. The FBX version number is read from bytes 23–26 of the binary header; version ≥ 7500 uses 64-bit node offsets instead of 32-bit, which the parser selects automatically via an `is64bit` flag.

---

### 12.3 Core Data Structures

The importer builds a tree of `FBXNode` objects during parsing, then extracts typed scene objects from that tree into an `FBXScene`.

**`FBXNode`** — A single node in the parsed document tree. Every node has a name, a list of typed `FBXProperty` values (its positional arguments), and a list of nested child `FBXNode` objects. Helper methods `FindChild` and `FindChildren` allow the extraction phase to navigate the tree without manually scanning the child vector.

**`FBXProperty`** — A single typed value within a node's property list. The FBX binary format uses 13 single-byte type codes: scalar types (`Y`=int16, `C`=bool, `I`=int32, `F`=float, `D`=double, `L`=int64) and array/blob types (`f`=float[], `d`=double[], `l`=int64[], `i`=int32[], `b`=bool[], `S`=string, `R`=raw bytes). Array types carry a 12-byte header specifying count, encoding, and compressed length; an encoding value of 1 means the payload is zlib-DEFLATE compressed. The importer decompresses these inline using its own hand-rolled DEFLATE decoder (no zlib dependency).

**`FBXScene`** — The assembled output. Contains:

| Collection | Type | Description |
| --- | --- | --- |
| `models` | `FBXModel[]` | Scene nodes — Mesh, Camera, Light, or Null group. |
| `geometries` | `FBXGeometry[]` | Raw polygon soups before triangulation. |
| `materials` | `FBXMaterial[]` | Lambert / Phong / PBR-like surface descriptions. |
| `textures` | `FBXTexture[]` | File paths, UV transforms, and wrap modes. |
| `cameras` | `FBXCamera[]` | FoV, near/far planes, aspect ratio, interest position. |
| `lights` | `FBXLight[]` | Point / Directional / Spot / Area with intensity and shadow flags. |
| `animStacks` | `FBXAnimStack[]` | Named animation clips with start/stop timing. |
| `animLayers` | `FBXAnimLayer[]` | Layers within each stack. |
| `animCurveNodes` | `FBXAnimCurveNode[]` | Animated properties (Lcl Translation / Rotation / Scaling). |
| `animCurves` | `FBXAnimCurve[]` | Per-axis keyframe time/value/flag arrays. |

Each collection is accompanied by an `unordered_map<int64_t, int>` lookup table (e.g. `modelByID`, `geometryByID`) mapping FBX object IDs to vector indices. These tables make O(1) connection resolution possible when the `Connections` section is processed.

The `FBXScene` also stores the global coordinate system metadata extracted from the `GlobalSettings` node: `upAxis` (0=X, 1=Y, 2=Z), `upAxisSign`, `frontAxis`, `coordAxis`, `unitScaleFactor`, and the animation time span.

---

### 12.4 Binary Parser

`ParseBinary` reads the root node list starting at byte offset 27, calling `ParseBinaryNode` recursively for each child until the null sentinel (13 or 25 zero bytes at file end) is encountered. Each node record contains:

- A 4- or 8-byte `endOffset` (the byte position of the record's end — used to skip unrecognised content safely).
- A 4- or 8-byte property count (`numProps`) and property list byte length (`propListLen`).
- A 1-byte name length followed by the name string.
- The property list, decoded property-by-property via `ParseBinaryProperty`.
- Nested child nodes, parsed recursively until the sentinel-guarded `childrenEnd` offset is reached.

A critical safety check validates `endOffset` and `numProps` against the actual file size before any allocation. A corrupt FBX can carry a fabricated `numProps` value large enough to cause `vector::reserve` to request gigabytes of memory, triggering abort via the custom new-handler. The importer rejects any record whose claimed extents exceed the file size.

The built-in DEFLATE decoder handles the three block types defined in RFC 1951 — stored (type 00), fixed Huffman (type 01), and dynamic Huffman (type 10) — sufficient to decompress any FBX array block produced by Blender, Maya, or 3ds Max.

---

### 12.5 ASCII Parser

`ParseASCII` tokenises the file text using a recursive descent approach:

- `SkipASCIIWhitespace` advances past spaces, tabs, newlines, and semicolon-prefixed comments.
- `ReadASCIIIdentifier` consumes an alphanumeric-plus-underscore token as a node name.
- `ReadASCIIString` handles quoted strings with backslash escaping.
- `ParseASCIIValue` reads a single property value (numeric literal, string, or array `*N { a: ... }`).
- `ParseASCIINode` reads one complete node: name, `:`, properties, and (optionally) a `{...}` child block.

The ASCII parser produces the same `FBXNode` tree as the binary parser. All subsequent extraction and connection-resolution code is shared between both paths.

---

### 12.6 Object Extraction and Connection Resolution

After parsing, `ExtractObjects` walks the `Objects` top-level node and dispatches each child to a type-specific extractor:

| Extractor | Reads | Populates |
| --- | --- | --- |
| `ExtractGeometry` | `Geometry` nodes | `m_scene.geometries`, vertex/normal/UV/tangent/material arrays |
| `ExtractModel` | `Model` nodes | `m_scene.models`, transform + shadow + visibility flags |
| `ExtractMaterial` | `Material` nodes | `m_scene.materials`, diffuse/spec/emissive/PBR fields |
| `ExtractTexture` | `Texture` nodes | `m_scene.textures`, filename + UV transform + wrap mode |
| `ExtractNodeAttribute` | `NodeAttribute` nodes | Camera and light attributes, linked by ID to their parent Model |
| `ExtractAnimStack/Layer/CurveNode/Curve` | Animation hierarchy | All four animation collections |
| `ExtractGlobalSettings` | `GlobalSettings` node | `upAxis`, `frontAxis`, `unitScaleFactor`, time span |

Properties70 sub-nodes (the `P` records in FBX) carry named properties for each object. The helpers `ReadP70Vec3`, `ReadP70Float`, `ReadP70Bool`, `ReadP70Int`, and `ReadP70String` scan these records by key name and return typed values, making the extraction code independent of FBX property ordering.

`ProcessConnections` then walks the `Connections` top-level node. Each `C` record describes one directed connection (`OO` = object-to-object, `OP` = object-to-property). The processor resolves:

- Parent-child node hierarchy (`FBXModel::parentID`).
- Geometry-to-Model links (`FBXModel::geometryID`).
- Material-to-Model links (`FBXModel::materialIDs`).
- Texture-to-Material links (filling `FBXMaterial::diffuseTexID` etc.).
- AnimCurve-to-AnimCurveNode axis links (`curveXID`, `curveYID`, `curveZID`).
- AnimCurveNode-to-Model links (`FBXAnimCurveNode::targetModelID`).
- AnimLayer-to-AnimStack membership and CurveNode-to-AnimLayer membership.

All lookup tables (`modelByID`, `geometryByID`, etc.) are populated during extraction so that every connection lookup in `ProcessConnections` is O(1).

---

### 12.7 Coordinate System Conversion

FBX files exported from Blender and Maya are typically right-handed Y-up. The engine uses left-handed Y-up (DirectX / GLTF convention). The conversion requires:

**Positions and translations:** Negate Z (`ApplyCoordFlip`):

```cpp
XMFLOAT3 ApplyCoordFlip(const XMFLOAT3& v) const { return { v.x, v.y, -v.z }; }
```

**Normals:** Same sign flip applied via `ApplyNormalFlip` (identical to coord flip for Y-up).

**Rotation matrices:** A similarity transform `M · R · M` where `M = diag(1, 1, -1)` (`ApplyRotationFlip`). This converts the rotation matrix from right-handed to left-handed space without changing the handedness of the basis vectors themselves.

For Z-up scenes (detected via `upAxis == 2`), the transform additionally swaps the Y and Z axes: `M · R · Mᵀ` where M maps Y→Z, Z→Y.

**Full FBX local transform matrix order** (from the `FBXTransform` struct, applied in `BuildTransformMatrix`):

```text
World = Parent × T(Lcl) × T(RotOffset) × T(RotPivot)
      × R(PreRot) × R(LclRot) × R(PostRot)⁻¹ × T(-RotPivot)
      × T(ScaOffset) × T(ScaPivot) × S(LclScale) × T(-ScaPivot)
```

For Blender exports, all pivots and offsets are typically zero, reducing this to the familiar `TRS` order.

Rotation channels support six Euler orderings (XYZ, XZY, YXZ, YZX, ZXY, ZYX), plus SphericXYZ for legacy files. The `EulerToMatrix` helper constructs the rotation matrix from the correct ordered product of `XMMatrixRotationX/Y/Z` based on the `rotationOrder` field.

---

### 12.8 Triangulation and Geometry Processing

FBX geometry is stored as a *polygon soup*: an arbitrary mix of triangles, quads, and n-gons. The index array uses a sign-encoding convention where the last vertex index of each polygon is stored as `~index` (bitwise NOT), making it negative. `TriangulateGeometry` fans each polygon into triangles using this convention:

1. Walk the `polygonVertexIndex` array; collect polygon vertices until a negative index is found.
2. Fan-triangulate each polygon: `(v0, v1, v2), (v0, v2, v3), ...` for n-gon → n-2 triangles.
3. Map normals, UVs, and tangents from FBX's reference modes to per-output-vertex data:
   - `ByPolygonVertex / Direct`: data is indexed in lock-step with the polygon vertex list.
   - `ByPolygonVertex / IndexToDirect`: data is indirected through a separate index array.
   - `ByVertex / Direct` and `ByVertex / IndexToDirect`: data is indexed by position vertex index.
4. Coordinate-flip positions and normals.
5. If FBX normals are absent, `ComputeFlatNormals` generates flat (face) normals from the cross-product of triangle edges.
6. If FBX tangents are absent, `ComputeTangents` generates tangent and handedness vectors from the UV gradient (required for normal mapping).

The output is a `std::vector<Vertex>` and `std::vector<uint32_t>` index array ready to pass directly to any of the four renderer upload paths.

---

### 12.9 Material Building

`BuildMaterial(fbxMat, baseDir, outMat)` converts an `FBXMaterial` struct to the engine's `Material` struct:

- Diffuse, ambient, specular, emissive, shininess, opacity, reflectivity, metalness, and roughness are copied directly from the parsed FBX values.
- Texture file paths are resolved relative to `baseDir` (the directory containing the FBX file). Absolute paths stored in the FBX are converted to relative paths where possible.
- UV transform values (`uvTranslationU/V`, `uvScalingU/V`, `uvRotation`, `wrapU/V`) are transferred from the `FBXTexture` struct to the output material for use by the renderer's sampler / UV transform logic.

The shading model field (`"lambert"`, `"phong"`, `"pbr"`) controls which material properties are forwarded: Lambert materials have no specular; PBR-like materials use the `metalness` and `roughness` fields instead of `shininess`.

---

### 12.10 Animation Export and Integration with SceneManager

`ConvertAnimations(fbxIDToModelSlot, outAnimations)` bridges FBX animation data to the `GLTFAnimation` format used by `GLTFAnimator`. This allows FBX animations to be played back through the GLTF animation system without a separate playback path. Each FBX `AnimStack` becomes one `GLTFAnimation`; each `AnimCurveNode` on a mesh model becomes one `GLTFAnimationChannel` targeting the corresponding `scene_models[]` slot. Time values are converted from FBX time units (1 second = 46,186,158,000 units) to seconds.

`SceneManager::ParseSceneAutoDetect` detects FBX files by the `.fbx` extension and routes loading through `FBXImporter::LoadFile`. The resulting `FBXScene` is consumed by the scene manager, which calls `TriangulateGeometry`, `BuildMaterial`, and uploads geometry and material data to the GPU through the standard model upload path. The `fbxIDToModelSlot` map built during loading is passed to both `ConvertAnimations` (for GLTF-format playback) and to `FBXAnimator::ParseAnimationsFromFBX` (for native per-axis FBX curve playback).

For native per-axis FBX curve fidelity — including pre-rotation, rotation order, and constant/linear interpolation modes — the `FBXAnimator` provides a dedicated playback path that evaluates the raw FBX curves directly (see [Section 13](#13-fbx-animation-system)).

[Back to Table of Contents](#table-of-contents)

---

## 13. FBX Animation System

**Source files:** `FBXAnimator.cpp/.h`

The `FBXAnimator` class provides native, per-axis FBX animation curve evaluation. It is a direct parallel to `GLTFAnimator` — same public interface, same `AnimationInstance` tracking, same scene-model write path — but evaluates FBX `AnimCurve` data directly rather than operating on pre-converted GLTF keyframe arrays.

---

### 13.1 Why a Native FBX Animator

The `FBXImporter::ConvertAnimations()` bridge to `GLTFAnimation` format is adequate for simple translation and scale animations. However, FBX rotation data carries extra context that is lost in conversion:

- **Pre-rotation** — a static offset added to every animated Euler frame in FBX right-handed space, before the handedness conversion. This accounts for the difference between an object's rest orientation in the DCC tool and the engine's coordinate convention.
- **Rotation order** — FBX supports six Euler orderings (XYZ, XZY, YXZ, YZX, ZXY, ZYX). Blindly assuming XYZ produces visually incorrect output for assets exported with a different order.
- **Constant (step) interpolation** — FBX encodes interpolation mode per-key-segment using run-length-encoded flags (`keyAttrFlags` / `keyAttrRefCount`). The GLTF format uses per-sampler interpolation mode; fine per-segment variation is lost on conversion.

`FBXAnimator` preserves all three of these by operating directly on the raw `FBXAnimCurve` data.

---

### 13.2 Core Data Structures

**`FBXAnimChannel`** — One animated property on one FBX model node. Contains:

| Field | Type | Description |
| --- | --- | --- |
| `targetModelSlot` | `int` | Direct `scene_models[]` index, resolved at parse time — no per-frame lookup. |
| `path` | `AnimationTargetPath` | TRANSLATION, ROTATION, or SCALE. |
| `curveX`, `curveY`, `curveZ` | `FBXAnimCurve` | Deep-copied at parse time; clip is self-contained. |
| `defaultX/Y/Z` | `float` | Static value used when a curve is absent for an axis. |
| `preRotation` | `XMFLOAT3` | Degrees — added in RH space before coordinate conversion. |
| `rotationOrder` | `int` | 0=XYZ ... 5=ZYX — controls `EulerToMatrix` axis product order. |

**`FBXAnimationClip`** — One FBX `AnimStack` expressed in engine-friendly form. Stores the stack name, `startTime` and `duration` in seconds, and the list of `FBXAnimChannel` objects. The clip is entirely self-contained after parse — no further references to the `FBXScene` are needed at runtime.

`AnimationInstance` (shared with `GLTFAnimator`) tracks per-clip playback state: `parentModelID`, `animationIndex`, `currentTime`, `playbackSpeed`, `isPlaying`, `isLooping`, `direction`, and `bounceGoingForward`.

---

### 13.3 Parse Phase — Building Clips from FBXScene

`ParseAnimationsFromFBX(fbxScene, fbxIDToModelSlot)` converts the assembled `FBXScene` animation data into `FBXAnimationClip` objects:

1. Build fast O(1) lookup maps for layers (`layerByID`), curve nodes (`cNodeByID`), and curves (`curveByID`).
2. For each `FBXAnimStack`, create a clip and compute `startTime` / `duration` from `localStart` / `localStop` converted from FBX time units to seconds.
3. Walk each layer → each `FBXAnimCurveNode` in that layer:
   - Skip nodes whose `targetModelID` has no entry in `fbxIDToModelSlot` (camera nodes, light nodes, and any node not mapped to a `scene_models[]` slot are ignored).
   - Map the `propertyName` string (`"Lcl Translation"`, `"Lcl Rotation"`, `"Lcl Scaling"`) to `AnimationTargetPath`.
   - Copy `preRotation` and `rotationOrder` from the corresponding `FBXModel` node.
   - Deep-copy all three resolved `FBXAnimCurve` objects (`curveX`, `curveY`, `curveZ`) so the clip holds its data independently.
4. If the stack's `localStart/localStop` is zero (some exporters omit this), compute `duration` from the last key time across all curves in the clip.
5. Push the clip only if it has at least one channel and a non-zero duration.

All curve data is deep-copied during the parse phase. After `ParseAnimationsFromFBX` returns, the `FBXScene` is no longer needed for animation playback.

---

### 13.4 The FBX Time System

FBX uses a fixed integer time base: **1 second = 46,186,158,000 FBX time units** (`FBX_TIME_UNIT`). All `keyTimes` values in `FBXAnimCurve` are stored in these units. The animator converts between seconds and FBX time units at the evaluation boundary:

- Stack timing: `localStart` and `localStop` (in FBX units) → divided by `FBX_TIME_UNIT` → seconds.
- Curve evaluation: `timeSeconds` → multiplied by `FBX_TIME_UNIT` → `timeFBX` (int64_t) → compared directly against `keyTimes` entries, avoiding floating-point precision loss in the key lookup.

---

### 13.5 Per-Frame Update — UpdateAnimations

`UpdateAnimations(deltaTime, sceneModels, maxModels)` is called once per frame for every active animation instance:

1. **Reset base pose** — `ResetLocalTRSToBase` walks the entire sub-hierarchy rooted at `inst.parentModelID` and resets each model's `animLocalTranslation`, `animLocalRotationQuat`, and `animLocalScale` back to the static base values from `ModelInfo`.
2. **Advance time** — `effectiveDelta` is computed from `deltaTime × |playbackSpeed|`, then signed by the direction (`FORWARD`, `REVERSE`, or `BOUNCE`). The signed delta is applied to `inst.currentTime`.
3. **Bounds handling:**
   - `FORWARD / isLooping`: overflow wraps around by subtracting the clip duration, preserving the overshoot fraction so looping is not frame-rate-dependent.
   - `FORWARD / !isLooping`: clamps to `animEnd` and sets `isPlaying = false`.
   - `REVERSE`: mirrors the forward logic at the start boundary.
   - `BOUNCE`: reverses `bounceGoingForward` at each boundary; stops if `!isLooping` after the first reversal.
4. **Apply channels** — `ApplyChannelToSlot` is called for every `FBXAnimChannel` in the clip (see [Section 13.6](#136-channel-evaluation-and-coordinate-conversion) below).
5. **Recompose world matrices** — `RecomposeWorldFromLocalTRS` walks the animated hierarchy and computes each model's world matrix from its updated `animLocalTranslation`, `animLocalRotationQuat`, and `animLocalScale`, composited through the parent chain.

---

### 13.6 Channel Evaluation and Coordinate Conversion

`ApplyChannelToSlot` evaluates the three FBX curves for one channel and writes the result into the target `ModelInfo`:

**Translation:**

```cpp
XMFLOAT3 flipped = ApplyCoordFlip({ vx, vy, vz });
info.animLocalTranslation = flipped;
```

`ApplyCoordFlip` negates Z to convert from FBX right-handed Y-up to engine left-handed Y-up.

**Rotation:**

```cpp
XMFLOAT3 totalEuler = { preRotation.x + vx, preRotation.y + vy, preRotation.z + vz };
XMMATRIX rotM       = EulerToMatrix(totalEuler, ch.rotationOrder);
XMMATRIX rotFlipped = ApplyRotationFlip(rotM);
XMFLOAT4 quat       = MatrixToQuaternion(rotFlipped);
quat = XMQuaternionNormalize(quat);
info.animLocalRotationQuat = quat;
```

Pre-rotation is added in FBX right-handed space (before the coordinate flip), so the DCC tool's rest-orientation offset is correctly folded in. `EulerToMatrix` builds the ordered rotation product for the node's specific `rotationOrder`. `ApplyRotationFlip` applies the similarity transform `M·R·M` (M = diag(1,1,-1)) to convert the rotation matrix to left-handed space. The result is converted to a normalised quaternion for storage.

**Scale:** No coordinate flip is needed — scale is axis-aligned and handedness-invariant.

---

### 13.7 Curve Interpolation — EvaluateCurve

`EvaluateCurve(curve, timeSeconds)` evaluates one FBX axis curve at a given time:

1. Convert `timeSeconds` to `timeFBX` (int64_t) by multiplying by `FBX_TIME_UNIT`.
2. Clamp to the first/last key value if outside the curve's range.
3. Find the segment containing `timeFBX` via a linear scan (curves are typically short; binary search is not needed for the key counts found in game assets).
4. Determine the interpolation type for that key segment via `GetInterpolationTypeForKey`:
   - FBX stores interpolation mode per-key-group using a run-length encoding: `keyAttrRefCount[i]` keys share `keyAttrFlags[i]`.
   - Flag bit `0x00000002` (Constant) → step interpolation: return `keyValues[i]`.
   - Flag bits `0x00000004` (Linear) or `0x00000008` (Cubic) → linear interpolation between keys.
   - Cubic is approximated as linear. True FBX cubic Hermite tangents are stored in the file but require the tangent handles stored separately in the attribute block; for the animation fidelity needed in games, linear approximation is sufficient and avoids the complexity of resolving the tangent references.

---

### 13.8 Playback API

`FBXAnimator` exposes the same playback interface as `GLTFAnimator`, allowing `ModelAnimator` to dispatch to either system transparently:

| Method | Description |
| --- | --- |
| `ParseAnimationsFromFBX` | Build all clips from an already-loaded `FBXScene`. |
| `CreateAnimationInstance` | Allocate an `AnimationInstance` for a root model. |
| `StartAnimation(parentModelID, clipIndex)` | Begin playback; creates instance if none exists. |
| `StopAnimation(parentModelID)` | Stop and reset time to start. |
| `PauseAnimation / ResumeAnimation` | Toggle `isPlaying` without resetting time. |
| `ForceAnimationReset` | Restart from `startTime` without stopping playback. |
| `SetAnimationSpeed(parentModelID, speed)` | Playback speed multiplier (negative values reversed). |
| `SetAnimationLooping(parentModelID, looping)` | Enable/disable loop-at-end behaviour. |
| `SetAnimationTime(parentModelID, time)` | Seek to an arbitrary time within the clip. |
| `SetAnimationDirection(parentModelID, dir)` | FORWARD / REVERSE / BOUNCE. |
| `AtAnimationEndFrame(parentModelID, frameIndex)` | Returns true when the clip is at its last frame. |
| `HoldAnimationAtFrame(parentModelID, frameIndex)` | Freeze playback at a specific frame index. |
| `GetAnimationCount / GetClip / GetAnimationDuration` | Queries on clip metadata. |
| `IsAnimationPlaying / GetAnimationTime` | Per-instance playback state queries. |
| `ClearAllAnimations / RemoveAnimationInstance` | Cleanup. |

---

### 13.9 Cross-Backend Support

`FBXAnimator.cpp` uses DirectX Math (`XMMATRIX`, `XMFLOAT3`, `XMMatrixRotation*`) throughout its rotation conversion code. On non-DX builds (OpenGL, Vulkan), these types are not available from system headers. The file defines its own equivalent stubs when the `CPGE_MATH_STUBS_DEFINED` guard is not already set:

```cpp
#define CPGE_MATH_STUBS_DEFINED
// Provides: XMMatrixRotationX/Y/Z, XMMatrixScaling, XMMatrixTranslation,
//           XMQuaternionNormalize, XMQuaternionSlerp, XMMatrixIdentity,
//           XMQuaternionRotationMatrix (Shepperd method),
//           operator*(Matrix4x4, Matrix4x4)
```

This ensures the animation code compiles and runs unchanged on all four backends without preprocessor branching in the hot path. The stubs use the same memory layout as the DirectX Math types so that no data marshalling is required at the boundary between the stub math and the engine's stored quaternion/matrix fields.

[Back to Table of Contents](#table-of-contents)

---

## 14. Lighting System

**Source files:** `Lights.cpp/.h`  
**Documentation:** [Light-Example-Usage.md](Light-Example-Usage.md)

The `LightsManager` class manages a collection of `Light` objects and serialises them to the GPU light buffer bound at constant buffer slot `b1` (per-model) and `b3` (global directional).

### Purpose

Real-time lighting requires both CPU-side management (creating, animating, and culling lights) and GPU-side packing (aligning light data to constant-buffer layout rules and uploading it before each draw call). The Lights system handles both sides.

### Light Types

| Type | Description |
| --- | --- |
| **Directional** | Infinite-distance light with a direction vector; models the sun or moon. No position, no attenuation. |
| **Point** | Omnidirectional light at a world-space position; attenuates with distance using a constant/linear/quadratic falloff model. |
| **Spot** | Directed cone of light at a position; defined by a direction vector and inner/outer cone angles. |

### LightStruct (GPU Layout)

Each light is packed into a `LightStruct` that respects the `std140` alignment rules required by OpenGL UBOs and the explicit packing rules for DX11/DX12 constant buffers. Fields include:
- Position (XMFLOAT3 + padding)
- Direction (XMFLOAT3 + padding)
- Colour (XMFLOAT4 — RGB + intensity)
- Attenuation constants (constant, linear, quadratic, range)
- Spot cone angles (inner/outer cosines)
- Type flag and enabled flag.

### Light Animation

The `LightsManager` supports three built-in light animation modes:

| Mode | Effect |
| --- | --- |
| **Flicker** | Random-period intensity oscillation simulating a candle or failing lamp. |
| **Pulse** | Sinusoidal intensity sweep for a breathing or heartbeat light effect. |
| **Strobe** | Square-wave on/off toggling at a configurable frequency. |

Animation is advanced each frame by the `LightsManager::Update(deltaTime)` call in the render loop.

### GLTF Integration

Lights defined in GLTF files via the `KHR_lights_punctual` extension are automatically imported by the SceneManager and registered with the `LightsManager` under their scene names. They can be manipulated at runtime by name after the scene loads.

[Back to Table of Contents](#table-of-contents)

---

## 15. Material & Texture System (PBR)

The engine implements a **Physically Based Rendering (PBR)** material model following the **metallic-roughness workflow** defined in the GLTF 2.0 specification.

### PBR Material Properties

| Property | Description | Default |
| --- | --- | --- |
| `baseColorFactor` | RGBA multiplier applied to the albedo texture | `(1, 1, 1, 1)` |
| `metallicFactor` | 0 = dielectric, 1 = full metal | `1.0` |
| `roughnessFactor` | 0 = mirror-smooth, 1 = fully diffuse | `1.0` |
| `emissiveFactor` | RGB multiplier for the emissive map | `(0, 0, 0)` |
| `alphaCutoff` | Discard threshold for `MASK` alpha mode | `0.5` |
| `doubleSided` | Whether backfaces are rendered | `false` |

### UV Transform Support

The `KHR_texture_transform` GLTF extension is fully supported. UV offset, rotation, and scale transforms read from the GLTF material are **baked into the vertex UV coordinates at parse time**. This means the vertex data already has the final UV values after loading — no shader variant or additional uniform is needed at runtime.

For FBX assets, UV transforms are similarly baked into vertex data during FBX import.

### Wrap Mode Control

Each model instance exposes `uvWrapU` and `uvWrapV` fields (values: `WRAP`, `MIRROR`, `CLAMP`). These are applied as sampler object parameters when the model's material is bound for rendering. On DX12, a static `WRAP` sampler is baked into the root signature and is not configurable at the instance level (this is a known limitation that will be addressed in a future update).

[Back to Table of Contents](#table-of-contents)

---

## 16. Visual FX Manager

**Source files:** `DX_FXManager.cpp/.h`, `DX12FXManager.cpp/.h`, `VULKAN_FXManager.cpp/.h`, `OpenGLFXManager.cpp/.h`  
**Documentation:** [FXManager-Example-Usage.md](FXManager-Example-Usage.md)

The `FXManager` (and its backend variants `DX12FXManager`, `VKFXManager`, `GLFXManager`) is a comprehensive visual effects engine that manages a queue of simultaneous real-time screen effects.

### Purpose

Visual transitions and effects are a fundamental part of any polished game — fade-ins, explosions, starfields, scrolling backgrounds, text scrollers, and loading overlays all need to run simultaneously, be queued in sequence, and be safely started/stopped from multiple threads. The FXManager handles all of this with a uniform API regardless of the active renderer.

### Effect Types

| Effect | Description |
| --- | --- |
| **Color Fade** | Full-screen fade in/out to any RGBA colour. Used for scene transitions and death/respawn sequences. |
| **Scroll Effect** | Horizontally or vertically scrolling background image at configurable pixel speeds. |
| **Particle Explosion** | CPU-simulated burst of coloured point particles with velocity, gravity, and lifetime. |
| **Starfield** | 2D parallax star layer system simulating depth-of-field in space environments. |
| **Warp Dot Tunnel** | Animated 3D warp-tunnel effect built from procedurally-placed colour dots converging on a vanishing point. Used for hyperspace / warp-speed transitions. |
| **Text Scroller** | Horizontally or vertically scrolling text string with configurable font, speed, and colour — used for credit rolls and news-ticker displays. |
| **Text Fade In/Out** | Smooth opacity transition for overlay text strings (loading messages, cutscene subtitles). The fade progress is tracked separately from timeout so effects that complete their fade are removed on `progress >= 1.0` rather than on a timer. |

### Queue-Based Architecture

Effects are submitted to an internal priority queue. Each effect record carries:
- Effect type and parameters.
- Duration, start time, and current progress (`0.0` to `1.0`).
- An optional **callback function** (`std::function<void()>`) that fires when the effect completes — used for chaining effects or triggering scene loads.
- A **bIsRendering** atomic flag that prevents the effect from being mutated or removed while the GPU is still drawing it.

Multiple effects can be active simultaneously (e.g., a starfield runs continuously underneath a fade that triggers once).

### Scene-Transition Safety

The correct scene-transition ordering is: fire fade first → call `StopAllFX()` → wait for `bIsRendering` to drain → mutate scene → call `RestoreFXAfterScene()`. Mutating the effects queue while any effect still has `bIsRendering = true` causes a use-after-free on the GPU-side vertex data for that effect.

### Backend Parity

| Backend | Class | Status |
| --- | --- | --- |
| DirectX 11 | `FXManager` | Complete — all effects supported |
| DirectX 12 | `DX12FXManager` | Complete — all effects supported |
| Vulkan | `VKFXManager` | Complete — all effects supported |
| OpenGL | `GLFXManager` | Complete — all effects supported |

All four implementations expose identical public APIs; game code addresses the correct global instance (`fxManager`) without needing to branch on the renderer.

### Performance

All trigonometric operations used by the warp tunnel and particle effects are routed through the `MathPrecalculation` lookup table system to avoid `sinf`/`cosf` calls in per-particle update loops.

[Back to Table of Contents](#table-of-contents)

---

## 17. Threading System

**Source files:** `ThreadManager.cpp/.h`, `ThreadLockHelper.h`  
**Documentation:** [ThreadManager-Example-Usage.md](ThreadManager-Example-Usage.md)

The `ThreadManager` class provides a complete, named-thread lifecycle management system for all of CPGE's concurrent operations.

### Purpose

A game engine must carefully manage several concurrent execution contexts — the render thread, the asset loader thread, the audio playback thread, the network thread, and the FX update thread. Without a structured system, creating, tracking, and cleanly shutting down these threads is error-prone. `ThreadManager` provides that structure.

### Named Thread Identification

All threads in CPGE are identified by a `ThreadNameID` enum value rather than raw OS thread IDs. This allows log messages, status queries, and shutdown signals to reference threads by logical name rather than opaque integers. Registered names include (among others):
- `THREAD_RENDERER` — the primary render loop.
- `THREAD_LOADER` — the IO asset loader thread.
- `THREAD_AUDIO` — the XMMODPlayer / SoundManager audio mixing thread.
- `THREAD_NETWORK` — the NetworkManager receive/send loop.
- `THREAD_AI` — the GamingAI analysis thread.
- `THREAD_FILEIO` — the FileIO queued operation thread.

### Thread Control Operations

`ThreadManager` exposes:
- **Start / Stop / Pause / Resume** — lifecycle control for any named thread.
- **IsRunning / IsPaused** — real-time status queries safe to call from any thread.
- **WaitForThread** — blocking wait with optional timeout for orderly shutdown sequencing.
- **Shared Variables** — a thread-safe key-value store for inter-thread communication without raw shared memory.

### Lock Management

All locking in the engine uses `ThreadManager`-created named `std::mutex` objects. The `ThreadLockHelper` class provides **RAII-style lock acquisition and release**:

```cpp
// Lock is acquired on construction, released on destruction (even if an exception fires).
ThreadLockHelper lock(threadManager.GetLock("SceneManager"));
// ... protected operations ...
// Lock is automatically released here when lock goes out of scope.
```

The `ThreadLockHelper` also supports **multiple-lock acquisition** with deadlock-avoidance ordering (always acquire locks in the same registered order), and **timeout-based acquisition** to detect potential deadlocks and report them to the Debug system.

### Graceful Shutdown

During application exit, `ThreadManager` sends a stop signal to all registered threads in dependency order (audio first, then loader, then render), waits for each to acknowledge, and then releases resources. This prevents crashes from renderer destruction racing against an audio callback or loader completing a GPU buffer upload.

[Back to Table of Contents](#table-of-contents)

---

## 18. IO Loader Thread

**Source files:** `IOLoaderThread.cpp/.h`

The `IOLoaderThread` is CPGE's dedicated background asset loader — it keeps the render thread free to maintain 60 fps while potentially large model, texture, and audio assets load from disk in parallel.

### Purpose

Synchronous asset loading on the render thread stalls the frame pipeline and produces visible hitches. The `IOLoaderThread` moves all disk-bound work off the render thread, signalling completion through atomic flags and condition variables so the render thread can proceed with a minimal stub (e.g., a loading-spinner FX) until the real content is ready.

### Operation Model

1. Game code submits a load request (file path + callback) to the `IOLoaderThread` queue.
2. The loader thread picks up the request, performs the file read (possibly decompressing via `PUNPack`), parses the asset, and uploads it to GPU memory.
3. On completion, an atomic completion flag is set and the optional callback is invoked — safely dispatching back to the render thread's command queue if a GPU operation is required.
4. The render thread polls the completion flag each frame (zero cost if not set) and swaps the stub resource for the final loaded resource.

This model ensures that neither the render thread nor the loader thread ever blocks waiting on the other.

### Thread Safety

The `IOLoaderThread` uses `ThreadManager`-managed locks and is registered as `THREAD_LOADER`. All GPU buffer creation calls that must happen on the render thread (DX12 command list recording, Vulkan command submission) are marshalled through a cross-thread command queue rather than called directly from the loader thread.

[Back to Table of Contents](#table-of-contents)

---

## 19. Sound Effects Manager (SoundManager)

**Source files:** `SoundManager.cpp/.h`  
**Documentation:** [SoundManager-Example-Usage.md](SoundManager-Example-Usage.md)

The `SoundManager` class provides a full-featured, priority-queued sound effects system built on **DirectSound** (Windows), with planned expansion to other platforms.

### Purpose

Sound effects in a game need priority management (a gunshot should not be delayed waiting for a quieter ambient sound to finish), cooldown control (prevent the same SFX from being triggered too rapidly), stereo positioning, and smooth fade transitions. The `SoundManager` handles all of this through an asynchronous worker thread so that SFX playback never blocks the render loop.

### Key Design Decisions

DirectSound was chosen over XAudio2 as the primary audio output layer after XAudio2 exhibited reliability issues in multi-threaded scenarios during development. DirectSound's simpler explicit buffer model provides more predictable behaviour and easier debugging at the cost of lacking some of XAudio2's higher-level DSP features.

### Priority Queue System

Each sound-play request carries a priority integer. The `SoundManager` maintains an internal `std::priority_queue` of pending requests. When multiple sounds compete for available mixing channels, higher-priority sounds pre-empt lower-priority ones. Sounds with equal priority are serviced in submission order.

### Fade-In Effects

The `SoundManager` supports smooth **fade-in on start** — the initial volume ramps from 0 to the requested level over a configurable duration. This prevents audio pops when a loop is activated and is also used for crossfade-style transitions between ambient layers.

### Cooldown System

Each sound definition has an optional cooldown period. If the same sound is requested within its cooldown window (e.g., a footstep SFX triggered too rapidly), the request is silently dropped. This prevents audio spam without requiring game code to track playback timing manually.

### Stereo Positioning

The `SoundManager` supports **left / right / centre** stereo balance via DirectSound's pan control. Full 3D positional audio (HRTF) is planned for a future release. Audio physics (Doppler effect, distance attenuation) is defined in the `Physics` class (Section 22) and feeds into stereo balance calculations.

### Threading Model

All DirectSound buffer operations (create, fill, play, stop, release) run on the `THREAD_AUDIO` worker thread managed by `ThreadManager`. Game code submits play requests to a lock-free queue; the audio thread drains the queue each tick.

[Back to Table of Contents](#table-of-contents)

---

## 20. Music Playback — XMMODPlayer

**Source files:** `XMMODPlayer.cpp/.h`  
**Documentation:** [XMMODPlayer-Example-Usage.md](XMMODPlayer-Example-Usage.md)

The `XMMODPlayer` class is a completely in-house implementation of an **Extended Module (XM)** tracker file player — one of the most distinctive subsystems in CPGE.

### Purpose

Rather than using MP3 or OGG files that stream fixed compressed audio, CPGE offers an XM tracker player. XM files encode music as a set of **patterns** (sequences of note events) played across up to 32 channels, with samples (short PCM clips of instruments) referenced by note. This means:
- An XM file containing multiple full musical pieces is still far smaller in storage than equivalent MP3 files.
- Music can transition smoothly between patterns mid-playback (e.g., jump from an intro pattern to a looping verse at the exact beat boundary), enabling adaptive, interactive music without cross-fades.
- Multiple songs can live in a single XM file as separate pattern sequences, accessible by pattern index.

### XM Format Support

The player implements the full Fast Tracker 2 XM specification, including:

- **Multi-channel mixing** — up to 32 simultaneous audio channels mixed in software to a stereo output stream.
- **Volume / panning envelopes** — smooth per-note volume and pan curves defined in the XM instrument data.
- **Effects** — the complete XM effect table: vibrato, tremolo, portamento (tone slide), arpeggio, volume slide, note delay, note cut, sample offset, and many more.
- **Bidirectional and ping-pong looping** — instrument samples loop correctly according to their XM loop flags.
- **Pattern jump commands** — the engine's XM player exposes direct pattern-sequence navigation APIs, allowing game code to queue a jump to a specific pattern number. This is the mechanism behind the **structured playlist** system (described in ABOUT.md) where multiple songs coexist within a single XM module file.

### Audio Output

Mixed audio is output at **44.1 kHz stereo** via DirectSound on Windows. The mixing callback runs on the dedicated `THREAD_AUDIO` worker thread so playback is never interrupted by render hiccups.

### Volume and Fade Controls

The player supports:
- **Global volume** — a master mixing gain applied to all channels simultaneously.
- **Per-channel volume** — independent gain per XM channel for fine-grained audio balancing.
- **Fade-in / fade-out** — smooth exponential volume ramps with configurable duration.
- **Hard pause / resume** — immediate silence (mutes all channels instantly, preserving playback position for a clean resume).

### Playlist Configuration

The active XM file list is defined in `Includes.h`:

```cpp
inline const std::filesystem::path xmFilePlaylist[] = { L"thevoid.xm", L"electro2.xm", L"battle.xm" };
inline const std::filesystem::path IntroXMFilename  = "thevoid.xm";
```

The global volume cap is also defined there: `const int MAX_GLOBAL_VOLUME = 64`.

[Back to Table of Contents](#table-of-contents)

---

## 21. Media Player — WinMediaPlayer

**Source files:** `WinMediaPlayer.cpp/.h`, `MoviePlayer.cpp/.h`

The `WinMediaPlayer` class provides **MP3 and M4A** music streaming via Windows Media Foundation, and `MoviePlayer` provides **in-game video playback** (cutscenes, intro movies) using the same Media Foundation pipeline.

### Purpose

While the XMMODPlayer handles the majority of in-game music needs, there are scenarios where full MP3/M4A streaming is preferred (e.g., licensed music tracks, pre-composed cinematic music). The `WinMediaPlayer` handles this use case. `MoviePlayer` extends this into video, decoding H.264 / VC-1 video streams from MP4 / WMV containers and rendering each decoded frame as a texture on a fullscreen quad.

### Media Foundation Architecture

Both systems use:
- `MFCreateSourceReaderFromURL` to open media files.
- `IMFSourceReader` to pull compressed samples.
- The Media Foundation transform pipeline to decode to PCM audio / raw video frames.
- For video: decoded BGRA frames are uploaded to a staging texture each frame and then copied to a GPU shader resource view.

Per-frame COM allocations that were previously performed inside `DrawVideoFrame` (a significant source of shutdown-time crashes) have been hoisted to class-level member `ComPtr<>` objects and are explicitly reset in `Cleanup()` and `Resize()` calls, eliminating both the per-frame heap cost and the race-condition crashes on clean exit.

[Back to Table of Contents](#table-of-contents)

---

## 22. Text-to-Speech Manager (TTSManager)

**Source files:** `TTSManager.cpp/.h`  
**Documentation:** [TTSManager-Example-Usage.md](TTSManager-Example-Usage.md)

The `TTSManager` provides **Text-to-Speech (TTS)** output for in-game dialogue, accessibility features, or developer diagnostic read-back.

### Purpose

TTS allows in-game events, NPC dialogue lines, tutorial instructions, or accessibility narration to be spoken aloud without requiring pre-recorded audio assets for every string. It also provides a valuable debugging tool — hearing a diagnostic message spoken aloud is sometimes faster than reading log output during active gameplay.

### Capabilities

- **Multiple simultaneous channels** — independent TTS streams can operate concurrently (e.g., a game event voice and a background ambient narration).
- **Voice selection** — where the host OS provides multiple installed TTS voices, the engine can select and configure them individually.
- **Volume control** — TTS volume is independently configurable via `TTSVolume` in `GameConfig.cfg`.
- **Graceful degradation** — if TTS initialisation fails (e.g., no TTS engine installed), the engine logs a warning and continues operating without TTS rather than treating it as a fatal error.

The `UseTTS` flag in `GameConfig.cfg` allows TTS to be globally enabled or disabled at runtime without a rebuild.

[Back to Table of Contents](#table-of-contents)

---

## 23. Input Systems

### 23.1 Keyboard Handler

**Source files:** `KeyboardHandler.cpp/.h`, `KBHandlersCode.cpp`  
**Documentation:** [KeyboardHandler-Example-Usage.md](KeyboardHandler-Example-Usage.md)

The `KeyboardHandler` is a **cross-platform singleton** keyboard input system designed for real-time game loops.

#### Purpose

Reading keyboard input in a game requires more than just checking `GetAsyncKeyState()` — it requires debouncing, key-combination detection, hotkey registration with callbacks, and AI-integration key logging. The `KeyboardHandler` provides all of this through a thread-safe, minimal-latency interface.

#### Key Features

- **Lock-free key state queries** — the hot path (`IsKeyDown`, `IsKeyUp`, `WasKeyPressed`) uses atomics rather than mutexes to avoid blocking the render loop at query time.
- **Key combination detection** — up to a configurable maximum of simultaneous keys are tracked; combinations such as `Ctrl+Alt+S` are detected through a set intersection check at query time.
- **Hotkey callback registration** — game code registers a key combination and a `std::function<void()>` callback; the handler invokes it on the next game loop tick when the combination is detected.
- **Key logging for AI** — the handler optionally records key presses with timestamps to a structured log consumed by the `GamingAI` subsystem for player behaviour analysis.
- **Platform support** — Windows uses `GetAsyncKeyState` / `WM_KEYDOWN` / `WM_KEYUP`; Linux uses X11 events; macOS uses Cocoa event routing; Android/iOS use touch-mapped virtual key events.

#### KBHandlersCode.cpp

`KBHandlersCode.cpp` contains the engine's own default keyboard handling logic — the standard response functions for keys like `Escape`, `F1`–`F12`, `Home` (screen recorder toggle), and debug overlays. Game-specific keys are registered on top of these defaults.

### 23.2 Joystick & GamePad System

**Source files:** `Joystick.cpp/.h`  
**Documentation:** [Joystick-Example-Usage.md](Joystick-Example-Usage.md)

The `Joystick` class provides Windows gamepad and joystick input using the DirectInput / WinMM joystick API (current), with XInput support planned.

#### Purpose

Both 2D (menu navigation, scrolling shooters) and 3D (flight sims, adventure games) game styles need gamepad input. The `Joystick` class provides a unified interface for both movement paradigms with configurable sensitivity and deadzone.

#### Key Features

- **Auto-detection** — up to 2 connected joysticks are detected automatically at startup; the configuration is refreshed on reconnect.
- **2D Mode** — X/Y axes map to a 2D movement vector; button mappings drive game actions (fire, jump, pause, etc.).
- **3D Mode** — X/Y axes drive camera strafing/forward motion; Z axis and rotational axes drive camera pitch/yaw. Integration is direct with the Camera class — the Camera exposes `Move3D(dx, dy, dz)` and `Rotate(pitch, yaw)` which the Joystick calls each frame.
- **Deadzone handling** — configurable deadzone radius prevents axis drift from worn hardware.
- **Sensitivity** — configurable via `joystickSensitivity` and `joystickRotationSensitivity` in `GameConfig.cfg`.
- **Custom button mappings** — per-player button remapping is serialised to JSON files and reloaded on startup.
- **Multi-player** — up to `MAX_PLAYERS` (configurable in `Includes.h`, default 1) players are supported, each mapped to an independent `Joystick` instance.

[Back to Table of Contents](#table-of-contents)

---

## 24. Physics Engine

**Source files:** `Physics.cpp/.h`  
**Documentation:** [Physics-Example-Usage.md](Physics-Example-Usage.md)

The `Physics` class is a comprehensive, self-contained physics simulation system covering rigid body motion, collision detection and response, ragdoll articulation, projectile mechanics, particle physics, and audio physics.

### Purpose

Physics in CPGE is not an external engine (no Bullet, no PhysX, no Havok). It is a purpose-built, domain-specific solver designed to run efficiently within the engine's frame budget without external library constraints. The goal is correctness in the scenarios CPGE games actually encounter — not a general-purpose rigid-body simulator for every conceivable scenario.

### Architecture

```text
Physics System
├── Integration (Euler, Verlet, Runge-Kutta 4)
├── Collision Detection
│   ├── Broad Phase  (Spatial Hashing)
│   ├── Narrow Phase (AABB, Sphere, OBB, Convex Hull)
│   └── Continuous   (Swept volume, time-of-impact)
├── Collision Response
│   ├── Impulse resolution
│   ├── Restitution (bounciness coefficient)
│   └── Friction (Coulomb model)
├── Gravity Fields (multiple, variable, distance-attenuated)
├── Ragdoll System (joint constraints, constraint solving)
├── Projectile / Newtonian Motion
├── Particle System Physics (wind, drag, gravity)
├── Audio Physics (Doppler, 3D propagation, occlusion)
└── Path Calculation (Bezier curves, splines, 2D/3D)
```

### Key Capabilities

- **Curved Path Calculations (2D and 3D)** — up to 1024 coordinate spline paths for smooth entity movement along pre-defined routes (enemy patrol paths, cutscene camera tracks, missile trajectories).
- **Reflection Physics** — accurate surface reflection vectors with configurable restitution (bounciness) and friction coefficients, used for projectile ricochets and ball-style physics.
- **Variable Gravity System** — multiple gravity fields can coexist in the scene, each with a direction, magnitude, and distance-based falloff. Entities experience the combined gravity from all active fields.
- **Ragdoll System** — joint-based articulated bodies with constraint solving for death animations, physics-driven character knockback, and debris scattering.
- **Newtonian Motion** — full F = ma integration with mass, velocity, acceleration, drag, and impulse forces. Projectile calculations include launch angle, gravity integration, and time-of-flight estimation.
- **Audio Physics** — 3D sound propagation using distance/angle-to-listener calculations, Doppler-effect pitch shifting for moving sound sources, and basic occlusion (wall/obstacle attenuation) feeding into the SoundManager's stereo balance control.
- **Particle System Physics** — each particle in an explosion or environmental effect receives an initial velocity, a gravity vector, a drag coefficient, and a wind force, with per-particle Euler integration run every physics tick.

### MathPrecalculation Integration

All trigonometric operations inside the physics update loops (`sin`, `cos`, `atan2`, `sqrt`) are routed through the `MathPrecalculation` lookup table system for maximum throughput.

[Back to Table of Contents](#table-of-contents)

---

## 25. Mathematics Precalculation System

**Source files:** `MathPrecalculation.cpp/.h`  
**Documentation:** [MathPrecalculation-Example-Usage.md](MathPrecalculation-Example-Usage.md)

The `MathPrecalculation` class provides a suite of **pre-computed lookup tables and fast-path macros** for the trigonometric and interpolation functions that appear most frequently in real-time game loops.

### Purpose

In a frame budget of ~16.7 ms (60 fps), calling `sinf` / `cosf` hundreds of times per frame (in particle systems, physics updates, and FX animations) measurably impacts performance on lower-end hardware. The `MathPrecalculation` system pre-computes these values at startup and replaces hot-path calls with table lookups — trading a small amount of accuracy (irrelevant at game-graphics precision) for a significant throughput improvement.

### Fast-Path Macros

| Macro | Equivalent |
| --- | --- |
| `FAST_SIN(x)` | `sinf(x)` via lookup table |
| `FAST_COS(x)` | `cosf(x)` via lookup table |
| `FAST_TAN(x)` | `tanf(x)` via lookup table |
| `FAST_ASIN(x)` | `asinf(x)` via lookup table |
| `FAST_ACOS(x)` | `acosf(x)` via lookup table |
| `FAST_ATAN2(y,x)` | `atan2f(y,x)` via lookup table |

### Colour Conversion

The system also provides:
- **RGB ↔ YUV** conversions for video processing (used by `MoviePlayer`).
- **Gamma correction** for physically-correct colour display.
- **Float colour conversions** for shader constant buffer packing.

### Interpolation & Easing

All standard interpolation types are provided:

| Function | Description |
| --- | --- |
| `Lerp(a, b, t)` | Linear interpolation |
| `SmoothStep(t)` | Hermite smoothstep (3t² - 2t³) |
| `SmootherStep(t)` | Ken Perlin's smoother step (6t⁵ - 15t⁴ + 10t³) |
| `EaseIn(t)` | Quadratic ease-in curve |
| `EaseOut(t)` | Quadratic ease-out curve |
| `EaseInOut(t)` | Symmetric quadratic ease |

These are used extensively by the Camera (Section 8), FXManager (Section 14), and Animation (Section 11) systems.

### Matrix Transformations

The `MathPrecalculation` class also provides helper functions for building common 3D transformation matrices — scale, rotation (X/Y/Z axes), translation, and combined TRS — used by the Model and Animation systems.

[Back to Table of Contents](#table-of-contents)

---

## 26. Networking Manager

**Source files:** `NetworkManager.cpp/.h`  
**Documentation:** [NetworkManager-Example-Usage.md](NetworkManager-Example-Usage.md)

The `NetworkManager` provides **TCP and UDP networking** for multiplayer game communication, server connections, and inter-process messaging.

### Purpose

Multiplayer games require reliable, low-latency network communication with session management, authentication, and extensible command dispatch. The `NetworkManager` provides this without relying on any third-party networking framework — everything from socket creation to packet framing and checksum validation is implemented in-house.

### Dual Protocol Support

| Protocol | Use Case |
| --- | --- |
| **TCP** | Reliable, ordered delivery — login/auth, chat, game-state synchronisation for slow-changing data. |
| **UDP** | Low-latency, best-effort — real-time position updates, input broadcasts, fast-changing game state. |

Both protocols can be active simultaneously for a single connection. The engine selects the appropriate protocol for each message category automatically based on registration at startup.

### Authentication System

The `NetworkManager` includes a basic session authentication layer:
- Login / logout with credential validation against the game server.
- Session token management with automatic refresh.
- Disconnect detection and reconnection with session restore.

### Packet Structure

Every packet has a fixed header containing:
- **Sequence number** — detects out-of-order delivery on UDP.
- **Checksum** — CRC-based integrity validation; corrupted packets are silently discarded.
- **Command code** — identifies the packet type for the command dispatch table.
- **Payload length** — allows safe deserialization of variable-length payloads.

### Command Dispatch

The `NetworkManager` uses an extensible command table — game code registers handler functions for each command code, and the manager invokes the correct handler when a packet of that type arrives. This keeps game-specific network logic out of the networking subsystem itself.

### Threading

The network receive and send loops run on `THREAD_NETWORK` managed by `ThreadManager`. All command handler invocations are marshalled to the game-loop thread's safe-invoke queue rather than called directly from the network thread, preventing race conditions on game-state data.

### Statistics

The `NetworkManager` tracks per-session statistics: packets sent/received, bytes sent/received, round-trip time (RTT), packet loss rate, and bandwidth utilisation. These are queryable at runtime and are surfaced in the Debug overlay when `showDebugInfo` is enabled.

[Back to Table of Contents](#table-of-contents)

---

## 27. Gaming AI System

**Source files:** `GamingAI.cpp/.h`  
**Documentation:** [GamingAI-Example-Usage.md](GamingAI-Example-Usage.md)

The `GamingAI` class is a real-time **player behaviour analysis and adaptive AI strategy generation** framework.

### Purpose

Adaptive AI — enemies and game systems that respond intelligently to the specific player's patterns — is a major differentiator in modern games. The `GamingAI` system observes player actions over time, builds a statistical model of player behaviour, and generates adaptive AI commands that counter the player's tendencies.

### Architecture

The system operates on two timescales:

1. **Per-frame real-time data collection** — every frame, the game submits player position, heading, action type, and outcome to the GamingAI's input buffer.
2. **Periodic background analysis** — every `analysisIntervalSeconds` (configurable, default 15 seconds), the `THREAD_AI` worker thread analyses the accumulated data buffer and updates the behaviour model.

### Behaviour Model

The behaviour model tracks:
- **Spatial heat maps** — where the player spends most time on each map.
- **Action frequency histograms** — which actions (fire, dodge, use item) the player performs most often in each scenario.
- **Success/failure rates** — per action type, per map zone, per opponent type.
- **Temporal patterns** — whether the player is more or less aggressive at certain game-clock times.
- **Cross-session learning** — when `enableCrossSessionLearning` is active, the model persists between game sessions and improves over multiple play sessions.

### AI Command Injection

The analysis output is a set of **AI behaviour directives** that can be injected into the enemy AI controller:
- "Player avoids the northern sector — funnel enemy spawns there."
- "Player predominantly uses rapid-fire weapons — increase enemy dodge frequency."
- "Player reaction time is slow (>250 ms) — increase attack rhythm."

These directives are expressed as a structured command set that the game's enemy control logic can query each AI tick.

### Configuration

Key configuration parameters include:
- `maxModelSizeBytes` — caps memory used by the behaviour model (default 256 MB).
- `analysisIntervalSeconds` — frequency of background analysis passes.
- `dataRetentionDays` — how many days of historical session data to retain.
- `learningRate` — how aggressively new observations update the model (0.0–1.0).
- `maxPlayerHistoryEntries` — ring buffer depth for per-player position history.

[Back to Table of Contents](#table-of-contents)

---

## 28. Script Manager

**Source files:** `ScriptManager.cpp/.h`  
**Documentation:** [Scripting-Example-Usage.md](Scripting-Example-Usage.md)

The `ScriptManager` loads, parses, and executes **CPGE Game Script (`.cgs`)** files — plain ASCII/UTF-8 text scripts that drive scene behaviour without requiring C++ code changes.

### Purpose

Not every scene interaction needs to be coded directly in C++. Cutscene sequencing, tutorial flows, mission objective triggers, and level event scripting are better expressed as data-driven scripts that designers or non-programmers can author and modify without touching the engine source. The ScriptManager provides this capability through a simple, purpose-built scripting language.

### Script File Format

Scripts live in `Scripts/<SCENE_NAME>.cgs` and are detected and loaded automatically during scene initialisation. Each file begins with a versioned header:

```
##CPGE_SCRIPT
##ScriptVersion: 1.1
##Scene: SCENE_GAMETITLE
##Author: <author>
##Description: <description>
```

Followed by the script body.

### Command Reference

| Command | Purpose |
| --- | --- |
| `VAR` | Declare a typed variable (`int`, `float`, `bool`, `string`) |
| `FOR / BEGIN / END` | Counted loop block |
| `Execute` | Call a registered C++ engine function by name |
| `QUIT` | Terminate the script |
| `ALERT` | Display a message box or log message |
| `STOP` | Pause script execution |
| `POSITION` | Set a model or camera position by name |
| `PLAY_POSITION` | Jump to a specific XM pattern position |
| `GET_READY` | Trigger the pre-game "get ready" sequence |
| `RESET` | Reset a named variable or state |
| `SAVE / LOAD` | Save or load game state |
| `DETECT_COLLISION` | Register a per-frame collision rule |
| `WAIT` | Suspend execution for N milliseconds |
| `LABEL` | Define a jump target |
| `GOTO` | Unconditional jump to a LABEL |

### Execution Modes

Scripts can execute **synchronously** (blocking the calling thread) or **asynchronously** (in a background thread managed by `ThreadManager`). Per-frame collision rules registered via `DETECT_COLLISION` are evaluated every frame during `ScriptManager::Update(deltaTime)` regardless of synchronous/async mode.

### Engine Function Registration

The `Execute` command calls named C++ functions registered with the ScriptManager at startup. This provides a clean, extensible API surface between the script layer and the C++ engine — adding a new scriptable function requires only a single registration call at init time.

[Back to Table of Contents](#table-of-contents)

---

## 29. File I/O System (FileIO)

**Source files:** `FileIO.cpp/.h`  
**Documentation:** [FileIO-Example-Usage.md](FileIO-Example-Usage.md)

The `FileIO` class provides a **queued, prioritised, asynchronous** file I/O system for all disk access within the engine.

### Purpose

Synchronous file I/O on the render or game-logic thread introduces unpredictable latency spikes from OS disk scheduling. The `FileIO` system queues all disk operations, executes them on the `THREAD_FILEIO` worker thread in priority order, and delivers results via callbacks — keeping every other thread responsive.

### Key Capabilities

- **Priority queue** — each I/O request carries a numeric priority. High-priority loads (e.g., the next level's geometry) are serviced before low-priority background operations (e.g., flushing telemetry logs).
- **Full file operations** — read, write, append, delete, copy, move, rename, and directory create/list/delete.
- **PUNPack integration** — read operations can transparently decompress data packed with `PUNPack` before delivering it to the callback (see Section 33).
- **Statistics** — the `FileIO` system tracks bytes read/written, operation counts, queue depth, and peak queue wait times, all accessible at runtime.
- **Error handling and recovery** — failed operations invoke an error callback rather than throwing; game code decides how to recover without crashing the I/O thread.

### Queue Management

The task queue is a `std::priority_queue` of `FileIOTask` records. Each task specifies: operation type, file path, optional in-memory buffer, priority level, success callback, and error callback. The worker thread pops tasks from the queue, executes them, and fires the appropriate callback.

[Back to Table of Contents](#table-of-contents)

---

## 30. Configuration System (GameConfig.cfg)

**Source files:** `Configuration.cpp/.h`

The `Configuration` class manages reading, validating, and writing `GameConfig.cfg` — the engine's primary user-configurable settings file.

### Purpose

Runtime settings (resolution, volume levels, control sensitivity, renderer type, display mode) should be adjustable without recompiling the engine. `GameConfig.cfg` is a human-readable JSON file that the engine reads at startup and writes back on clean exit.

### File Format

`GameConfig.cfg` is a flat JSON object. Example extract:

```json
{
    "rendererType": 2,
    "resolutionWidth": 800,
    "resolutionHeight": 600,
    "refreshRate": 60,
    "enableVSync": true,
    "masterVolume": 64,
    "musicVolume": 16,
    "fov": 60.0,
    "nearPlane": 0.1,
    "farPlane": 1000.0,
    "showDebugInfo": true,
    "chksum": 1.288e+16
}
```

### Anti-Tampering Checksum

The configuration file is protected by a **floating-point checksum** (`chksum` field). At startup, the engine recomputes the checksum over all other fields and compares it against the stored value. If they do not match, the configuration is treated as tampered or corrupted and is reset to defaults before proceeding. This prevents users from injecting impossible values (e.g., negative volumes, out-of-range resolutions) that would crash the engine.

### Member Access Pattern

All configuration fields are nested inside a `MyConfig myConfig` member of the `Configuration` class. Access always uses `config.myConfig.<field>` — accessing `config.<field>` directly is incorrect and will not compile.

### Key Configuration Fields

| Field | Type | Purpose |
| --- | --- | --- |
| `rendererType` | int | 0=DX11, 1=DX12, 2=OpenGL, 3=Vulkan |
| `resolutionWidth/Height` | int | Window / fullscreen resolution |
| `refreshRate` | int | Target refresh rate (Hz) |
| `enableVSync` | bool | V-Sync on or off |
| `masterVolume` | int | Global audio master volume (0–64) |
| `musicVolume` | int | XM / MP3 music volume |
| `ambientVolume` | int | Ambient SFX volume |
| `dialogVolume` | int | Dialogue / TTS volume |
| `fov` | float | Camera field of view in degrees |
| `nearPlane / farPlane` | float | Projection clipping planes |
| `joystickSensitivity` | float | Gamepad axis sensitivity |
| `showDebugInfo` | bool | Enable/disable debug overlay |
| `displayMode` | int | Windowed / fullscreen / borderless |
| `msaaEnabled / antiAliasingEnabled` | bool | MSAA / FXAA toggles |

[Back to Table of Contents](#table-of-contents)

---

## 31. Exception Handler & Debug System

**Source files:** `ExceptionHandler.cpp/.h`, `Debug.cpp/.h`  
**Documentation:** [ExceptionHandler-Example-Usage.md](ExceptionHandler-Example-Usage.md)

The `ExceptionHandler` and `Debug` classes together provide CPGE's comprehensive crash reporting and diagnostic logging infrastructure.

### ExceptionHandler

The `ExceptionHandler` installs low-level OS exception hooks at startup that intercept **both C++ exceptions and platform-level signals/SEH exceptions**:
- On Windows: `SetUnhandledExceptionFilter` (SEH) + `std::set_terminate` (C++ exceptions).
- On Linux/macOS: `sigaction` handlers for `SIGSEGV`, `SIGBUS`, `SIGFPE`, `SIGILL`, `SIGABRT`.
- On Android: NDK signal handlers with `/proc/self/maps` backtrace resolution.

On any unhandled fault, the handler writes a human-readable `Except-CallStack.log` to disk containing:
- Exception type, code, fault address, PID, TID, platform, and timestamp.
- Up to **25 annotated stack frames** resolved from symbol tables (DbgHelp on Windows, `libunwind` / `backtrace()` on Linux/macOS).
- A **breadcrumb trail** of the last N function names tracked via `RECORD_FUNCTION_CALL()` macro — these are the most recently-entered high-level functions, giving immediate context about what the engine was doing when it crashed.

**Debug vs Release:** The exception handler is only active in `_DEBUG` builds. Release builds skip writing the log entirely for performance and to avoid exposing internal symbols in shipped executables.

### Crash Dump Generation

In addition to the text log, the handler can generate a `.dmp` minidump file (Windows MiniDumpWriteDump) for post-mortem analysis in WinDbg or Visual Studio's crash dump viewer.

### Debug Logging System

The `Debug` class provides a structured logging interface used throughout every subsystem:

```cpp
debug.logLevelMessage(LogLevel::LOG_INFO,     L"Scene loaded successfully.");
debug.logLevelMessage(LogLevel::LOG_WARNING,  L"Texture not found — using fallback.");
debug.logLevelMessage(LogLevel::LOG_ERROR,    L"Failed to create vertex buffer.");
debug.logLevelMessage(LogLevel::LOG_CRITICAL, L"Renderer initialisation failed.");
```

Messages are written to:
- The **in-game console window** (if active, see Section 30).
- A **log file** on disk.
- The **Visual Studio Output window** via `OutputDebugStringW` in Debug builds.

Shader fallback diagnostics colour-code the failing object differently on screen (e.g., bright magenta) so broken shaders are visually identified without searching log files.

[Back to Table of Contents](#table-of-contents)

---

## 32. Console Window

**Source files:** `ConsoleWindow.cpp/.h`

The `ConsoleWindow` class provides an **in-game overlay console** similar to the developer console found in id Software and Valve engines — a drop-down terminal that renders on top of the game view, accepting typed commands and displaying log output in real time.

### Purpose

During development, being able to execute commands, read log output, and inspect state without Alt-Tabbing to Visual Studio's output window is invaluable. The console window provides this without interrupting the render loop.

### Key Features

- **Overlay rendering** — the console is drawn as a 2D panel via the Direct2D / DirectWrite layer, floating above all 3D content without interfering with the 3D render pipeline.
- **Log mirroring** — all `Debug::logLevelMessage` output is simultaneously written to the console window so no log output is ever lost to the file only.
- **Command input** — the text input field accepts command strings dispatched to registered handlers.
- **Scroll history** — the console maintains a ring buffer of the last N log lines, scrollable with the mouse wheel.
- **Toggle key** — the console is shown/hidden by a configurable key binding (default: tilde/backtick).

[Back to Table of Contents](#table-of-contents)

---

## 33. GUI System (GUIManager)

**Source files:** `GUIManager.cpp/.h`, `GUIWindows.cpp/.h`, `GUIConfigWindow.cpp/.h`

The `GUIManager` provides CPGE's built-in **Graphical User Interface** system — windows, buttons, sliders, tabs, and input fields rendered as 2D overlays using the Direct2D / DirectWrite layer.

### Purpose

Every game needs UI — main menus, options screens, in-game HUD, inventory panels, message dialogs. Rather than embedding a third-party UI framework (which would violate the no-external-wrappers philosophy), CPGE implements a lightweight but complete 2D GUI system natively.

### GUI Architecture

The GUI system uses a **layered, priority-sorted blit queue**. Each GUI element is assigned a layer (z-order) and a priority within that layer. The renderer draws elements back-to-front — background panels first, then content elements, then foreground decorations. This ensures correct transparency and overlap without a scene graph.

### Built-In Elements

| Element | Description |
| --- | --- |
| Window | Resizable, draggable panel with title bar and close button |
| Button | Rectangular or round click target with up/down/hover states |
| Slider | Horizontal or vertical value slider |
| Tab control | Multi-page tabbed panel |
| Text label | Static or dynamic text rendered via DirectWrite |
| Image | 2D texture blit with optional transparency |
| Input field | Keyboard text entry with cursor and selection |
| Check box | Boolean toggle control |

### Configuration Window

`GUIConfigWindow` is a built-in configuration options panel that surfaces the most common `GameConfig.cfg` settings (resolution, volume, quality settings) to the end user through the GUI system without requiring them to edit JSON files manually.

### Intuition System

CPGE's GUI is referred to internally as the **Intuition System** — a reference to the Amiga OS's GUI paradigm, reflecting the author's admiration for the original Amiga GUI architecture. The name is used throughout the codebase in comments and variable names to distinguish the engine's own GUI layer from any third-party UI toolkit.

[Back to Table of Contents](#table-of-contents)

---

## 34. Screen Recorder

**Source files:** `ScreenRecorder.cpp/.h`  
**Documentation:** [ScreenRecorder-Example-Usage.md](ScreenRecorder-Example-Usage.md)

The `ScreenRecorder` class provides **real-time game capture to MP4** — both video (from the D3D11 back buffer) and system audio (via WASAPI loopback) — without any third-party capture library.

### Purpose

Built-in screen recording lets players capture gameplay clips directly from the running game without third-party software. It is toggled with a single key press (default: `Home`) and produces a standard MP4 file in the game's working directory.

### Pipeline

```
Render Thread                           Audio Thread (dedicated)
─────────────────────────────────────   ──────────────────────────────────────
IDXGISwapChain1::GetBuffer(0)           WASAPI loopback → IAudioCaptureClient
  └─ CopyResource → STAGING texture      └─ 10ms PCM packets (silence fill)
       └─ Map (CPU read)                      └─ IMFSinkWriter::WriteSample
            └─ Pack BGRA rows                      [MF: PCM → AAC encoder]
                 └─ IMFSinkWriter::WriteSample
                      [MF: ARGB32 → NV12 → H.264]
```

### Encoding Specifications

| Parameter | Value |
| --- | --- |
| Video codec | H.264 (AVC) via Media Foundation |
| Audio codec | AAC via Media Foundation |
| Container | MP4 (`.mp4`) |
| Video colour space | NV12 (YUV 4:2:0) converted from BGRA at capture |
| Audio sample rate | 44.1 kHz stereo |
| A/V sync | Timestamps derived from a shared high-resolution clock; audio silence-filled on underrun |

### On-Screen Recording Indicator

While recording is active, a small blinking indicator is rendered via the GUI system in a corner of the screen so the player knows recording is in progress.

### Threading Model

The audio capture runs on a dedicated thread separate from both the render thread and the THREAD_AUDIO mixer thread to avoid introducing any latency into game audio playback while recording.

[Back to Table of Contents](#table-of-contents)

---

## 35. Compression System (PUNPack)

**Source files:** `PUNPack.cpp/.h`  
**Documentation:** [PUNPack-Example-Usage.md](PUNPack-Example-Usage.md)

`PUNPack` is CPGE's in-house **lossless data compression and packing** system used for asset packaging, configuration serialisation, and network packet compression.

### Purpose

Shipping game assets uncompressed wastes disk space and increases load times. PUNPack provides fast compression / decompression that is tightly integrated with the `FileIO` system's read pipeline — decompression can be applied transparently as part of a file read operation with no extra code in the calling subsystem.

### Capabilities

- **String and wide-string compression** — efficient encoding for text data such as script files and dialogue strings.
- **Structure serialisation / packing** — arbitrary C++ structs are serialised to a compact binary form with type tags for safe deserialisation.
- **Memory buffer compression** — arbitrary byte buffers can be compressed and decompressed with a single API call.
- **CRC / checksum calculation** — PUNPack provides CRC32 and custom checksum routines used by the Configuration system (`chksum` field) and the Network Manager (packet integrity validation).
- **Performance monitoring** — compression ratio and throughput statistics are tracked and available for tuning.

[Back to Table of Contents](#table-of-contents)

---

## 36. Randomiser Utility (MyRandomizer)

**Source files:** `MyRandomizer.cpp/.h`  
**Documentation:** [MyRandomizer-Example-Usage.md](MyRandomizer-Example-Usage.md)

`MyRandomizer` is a deterministic, seeded random number generation system designed specifically for the needs of real-time game logic.

### Purpose

C++'s standard `rand()` is non-reentrant, poorly seeded, and biased on many platforms. `MyRandomizer` wraps `std::mt19937` (Mersenne Twister) with a set of game-focused APIs that simplify common random-number tasks.

### Key Capabilities

- **Seeded integer and float generation** — generates uniform random integers and floats within specified ranges using the Mersenne Twister engine seeded from `std::random_device` at construction.
- **Unique selection** — returns N unique values from a range (without replacement), useful for card deals, random enemy placement without overlap, and loot tables.
- **Target attempt system** — returns `true` with a given percentage probability, useful for hit/miss calculations, item drop chances, and critical hit rolls.
- **Percentage generation** — generates a random integer in [0, 100] for percentage-based checks.
- **Tracker management** — per-instance state tracking allows multiple independent random streams to coexist without interfering.
- **Cross-session repeatability** — when given a fixed seed, `MyRandomizer` produces the same sequence every run — invaluable for reproducible test scenarios and level-generation debugging.

[Back to Table of Contents](#table-of-contents)

---

## 37. Blender Add-Ons

**Source files / Docs:** `Docs/Blender-AddOns/UIBuilder-Example-Usage.md`, `BlenderImports.cpp/.h`

CPGE ships with companion **Blender Add-On tools** that streamline the export pipeline from Blender to engine-compatible formats.

### Purpose

Blender is the recommended 3D authoring tool for CPGE content. Without custom export settings, Blender's default GLTF exporter may produce files that are not optimal for the engine (incorrect axis conventions, unbaked UV transforms, suboptimal material names). The CPGE Blender add-ons automate and enforce the correct export settings.

### UIBuilder Add-On

The `UIBuilder` Blender add-on (`Docs/Blender-AddOns/UIBuilder-Example-Usage.md`) provides:
- A custom export panel in Blender's 3D viewport sidebar that pre-fills the recommended CPGE GLTF export settings.
- Automatic UV transform baking before export so that `KHR_texture_transform` is fully baked into vertex UVs on export.
- Ship orientation pre-check — warns if the model's root transform is not aligned with the engine's expected facing direction before export.
- Material naming validation — ensures all material names are compatible with the engine's texture-slot lookup system.

### BlenderImports.cpp

On the engine side, `BlenderImports.cpp/.h` contains the specific import adaptations needed for Blender-exported GLTF files, including the axis-space conversion from Blender's right-handed Y-up/Z-forward convention to the engine's left-handed Y-up convention, applied at the GLTF node level during parse.

[Back to Table of Contents](#table-of-contents)

---

## 38. Steam Integration (Future)

**Source files:** none — Steam has **no implementation in the tree**.

Steam integration is deliberately excluded from all current builds. `MySteam.cpp/.h` and `MyUtils.cpp/.h` were dead code — in no build listing (`Linux/CMakeLists.txt`, root `CMakeLists.txt`, `CrossPlatformGameEngine.vcxproj` / `.filters`) and with no callers — and were removed on 25 November 2026. They remain recoverable from git history (for example `git show HEAD:MySteam.cpp`) if the wrapper is ever wanted back.

The vendored `steam/` headers remain in the repository, but the link library is absent on **every** platform: `steam/lib/linux64/` holds only `libsdkencryptedappticket.so`, and `steam/lib/win64/` holds only the encrypted-appticket DLL/lib. There is no `libsteam_api.so` / `steam_api.lib` / `steam_api.dll` anywhere in the repo, so the removed wrapper was unlinkable on Windows as well as Linux — it could never have been built as listed, on any platform, without a separately obtained Steamworks SDK library.

Steam stays excluded from all builds until a commercial release is actively prepared. Release-time procedure:

1. Obtain the Steamworks SDK through a Steam partner account ([partner.steamgames.com](https://partner.steamgames.com)) — it cannot be fetched from a public mirror.
2. Vendor `libsteam_api.so` (Linux) / `steam_api.lib` + `steam_api.dll` (Windows) under `steam/lib/<platform>/`.
3. Restore the `STEAM` wrapper from git history, or rewrite it against the SDK headers.
4. Wire it into `Linux/CMakeLists.txt` and `CrossPlatformGameEngine.vcxproj` behind `PLATFORM_LINUX` / `PLATFORM_WINDOWS` guards, linked only for release configurations.

Planned features are unchanged:
- Achievements and leaderboards via `ISteamUserStats`.
- Cloud saves via `ISteamRemoteStorage`.
- Overlay integration via `ISteamFriends`.
- DLC management via `ISteamApps`.

[Back to Table of Contents](#table-of-contents)

---

## 39. Licensing

CPGE is released as **free-to-use** for personal study, non-commercial, and commercial purposes under the following terms:

1. **Attribution is mandatory.** Any game, application, or product built on CPGE must clearly state that it was built using the *Cross Platform Gaming Engine (CPGE)*. The preferred form of attribution is displaying the CPGE startup screen. At minimum, a credit in the game's about/credits screen or documentation is required.

2. **No charge may be imposed for the engine itself.** If you sell a product built on CPGE, your price should reflect your content and work — not a premium for access to the engine.

3. **Modifications and derivative works are permitted** provided attribution to the original CPGE engine is retained.

4. **No warranty is provided.** CPGE is offered as-is. The author accepts no liability for damages arising from its use.

The `nlohmann/json` library included in CPGE is independently licensed under the **MIT License**. See [https://github.com/nlohmann/json](https://github.com/nlohmann/json) for its terms.

> "This system comes Free-To-Use for study/personal or commercial purposes. All that you are required to do is state in your game or application that the engine is based on the CPGE (Cross Platform Gaming Engine). That is it, folks — the only mandatory thing I ask for using this engine. Please always give recognition to those who ever helped you!"  
> — Daniel J. Hobson, Melbourne, Australia.

[Back to Table of Contents](#table-of-contents)

---

## 40. Contact & Contributions

| Channel | Link |
| --- | --- |
| **GitHub Repository** | [https://github.com/LordAries1972/CPGE](https://github.com/LordAries1972/CPGE) |
| **Project Website** | [https://ultimanium.com/](https://ultimanium.com/index.php?action=cpge) |
| **Donations** | [https://ultimanium.com/](https://ultimanium.com/index.php?action=makedonation) |
| **JSON Parser (Niels Lohmann)** | [https://github.com/nlohmann/json](https://github.com/nlohmann/json) |

Contributions are welcome via Pull Request on GitHub (subject to management approval via the project website). Bug reports and feature requests may be raised as GitHub Issues or on the CPGE forum board on the project website.

> **Note:** The project website blocks VPN and proxy connections. Please access it from a direct internet connection.

## 41. Donations and Support

All donations received for this project, will help assist in further development and enhancements to computer hardware so that the final goals can be achieved which utilises all latest technology at our descretion.  

Your support means a lot to the community as well as myself, as we build a better gaming world and one where gaming engines remain free and freeing you from the licensing agreements that developers like to avoid.

A Special Thank You goes to all our Supporters and donators.  A page on my website will soon be placed up once I have enough members to list.

---

*Document authored: 14 June 2026*  
*Engine version at authoring: v0.1.1897*  
*Author: Daniel J. Hobson — Melbourne, Australia*

[Back to Table of Contents](#table-of-contents)
