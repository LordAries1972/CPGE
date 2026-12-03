# AppleApp - Usage Guide

## Overview

`AppleApp` is the Apple app-entry and accessor namespace — the Apple
equivalent of `AndroidApp` (`AndroidApp.h/.cpp`), converted to macOS/iOS.
One file-scope static owns the native objects; everything else reads them
through plain C++ accessors that return `void*` / `std::string`, so no
Objective-C type ever appears in a `.h` included by pure C++. The files are
`AppleApp.h` (plain C++ header, guarded `#if defined(PLATFORM_APPLE)`) and
`AppleApp.mm` (Objective-C++ — AppKit/UIKit APIs are not callable from plain
C++).

## 2 December 2026 - AppleApp created (Metal port)

### Entry and lifecycle

There was no Apple entry point before this change — `main.cpp` was a single
`#if/#elif/#elif/#endif` chain (Windows `WinMain`, Linux `main()`,
`android_main()`) and an Apple build fell off the end with no entry symbol
at all. `main.cpp` now has one Apple arm (`#elif defined(PLATFORM_APPLE)`,
after the Android arm, before the final `#else` stub — the original arm
order is unchanged): a plain `int main(int argc, char* argv[])` that calls
`AppleApp::Run(argc, argv)`.

`AppleApp::Run()` creates the window / view / `CAMetalLayer`, spawns the
engine thread (which waits for the layer, then runs the shared preamble —
`config.loadConfig()`, `CreateRendererInstance()`,
`renderer->Initialize(hwnd, hInstance)` — then `RunEngine`), and then runs
`NSApplicationMain` (macOS) / `UIApplicationMain` (iOS) on the calling
(main) thread. It returns only at quit (the process exit code). Like
`android_main()`, the engine does not start until the window/layer exists.

AppKit/UIKit owns the run loop; the engine loop is driven from the
delegate, not from a C `main`. The main loop pumps nothing itself —
`PumpPlatformMessages()` is a no-op on Apple (returning `false` keeps the
main loop's cadence unchanged).

Lifecycle events handled in `AppleApp.mm` (the delegate), calling into the
shared shutdown/pause paths:

| Event | Behaviour |
|---|---|
| iOS `applicationDidEnterBackground` / `applicationWillEnterForeground` | Pause the render thread and release the drawable on background (mirroring Android's `APP_CMD_PAUSE` / `APP_CMD_RESUME`); the engine must not present while backgrounded. |
| iOS `applicationWillResignActive` (incoming call / Control Centre) | Pause audio and input, keep the frame loop idling, do not tear down the layer. |
| iOS `didReceiveMemoryWarning` | Purge texture caches / drop non-essential buffers; never a fatal. |
| macOS window close | The engine quits only when the last window closes (`applicationShouldTerminateAfterLastWindowClosed`). |
| macOS window minimise | Stop presenting while minimised (`IsWindowMinimized` is wired — on Linux/Android it is `false` unwired — or the loop burns CPU presenting to a hidden window). |
| macOS `applicationWillTerminate` | Sets `g_cpgeQuitRequested`, mirroring the Android `APP_CMD_DESTROY` path. |

### The accessor namespace

Same shape as `AndroidApp` (`SetApp` / `GetApp` / `GetAssetManager` /
`GetInternalDataPath` / `GetNativeWindow`); `android_app*` becomes
`NSApplication`/`NSWindow`/`NSView` (macOS) and
`UIApplication`/`UIWindow`/`UIView` + `CAMetalLayer*` (iOS); the asset
manager becomes `NSBundle.mainBundle`.

```cpp
// AppleApp.h — every accessor returns void* / std::string; the native
// objects stay owned by AppleApp.mm and are never released by callers.
namespace AppleApp
{
int Run(int argc, char* argv[]);            // entry: window + engine thread + app main loop
void* GetMetalLayer();                      // CAMetalLayer*, or nullptr before the window exists
void* GetNativeView();                      // NSView* (macOS) / UIView* (iOS), or nullptr
std::string GetExecutableDir();             // macOS: Contents/MacOS; iOS: the .app directory
std::filesystem::path GetBundleResourcePath(); // macOS: Contents/Resources; iOS: the .app directory
std::string GetWritableDataPath();          // macOS: ~/Library/Application Support/<bundle id>;
                                            // iOS: the Documents directory
float GetContentScale();                    // macOS: backingScaleFactor; iOS: UIScreen.scale
struct SafeAreaInsets { float top, bottom, left, right; };
SafeAreaInsets GetSafeAreaInsets();         // iOS notch / Dynamic Island / home indicator; macOS: zero
bool IsWindowMinimized();                   // macOS: NSWindow miniaturized; iOS: always false
void CenterWindow();                        // macOS only; no-op on iOS (fullscreen)
}
```

Consumers: `FileIO` (bundle assets — `ReadAppleBundleAsset()` resolves
through `GetBundleResourcePath()`), `WinSystemMacOS/IOS` (writable path,
window size, density), `Debug` (log file location), the Metal renderer
(`GetMetalLayer()` — the layer is owned by `AppleApp.mm` as the view's
layer; the renderer must not release it).

**Safe areas (iPhone/iPad):** the GUI layout must respect `safeAreaInsets`
— notch / Dynamic Island at the top, home indicator at the bottom. The
engine's GUI is drawn by the Metal renderer, not UIKit, so the insets are
read from the `UIView` and exposed here. Decision (2 December 2026): the
engine renders fullscreen and does **not** shift the GUI frame in v1 —
shifting the whole frame would desync touch coordinates from the GUI layout
and cut the bottom of the HUD, and shifting only the top bar needs
GUI-layout surgery that belongs in the GUI system, not the platform layer.
The insets are exposed so the game / GUI code can keep critical HUD out of
them later. The notch must never cover the top-right menu (the recording
toggle lives there).

**Orientation:** iPhone and iPad are landscape-locked
(`UIInterfaceOrientationMaskLandscape` in `Info.plist`,
`supportedInterfaceOrientations` returning landscape only) — the engine has
no portrait layout, mirroring Android's landscape lock. Rotation is a
`drawableSize` update on the same landscape orientation, not a layout
change.

**iPad multitasking / split view / Stage Manager:** the engine forbids
window resizing (known issue — `GameConfig.cfg` is checksum-protected and
the window size is fixed at startup), so split view is incompatible:
`UIRequiresFullScreen=YES` in `Info.plist`, so iPadOS never offers split
view or Slide Over. Recorded decision, not an oversight.

### Assets — bundle vs writable

- **Read-only game data** comes from the bundle:
  `GetBundleResourcePath()` (macOS `Contents/Resources`, iOS the `.app`
  directory). `FileIO::ReadAppleBundleAsset()` mirrors
  `ReadAndroidAsset()` exactly — same reject-`/`-and-`..` rule, same
  try-bundle-then-filesystem order in `ExecuteStreamReadFile`, as a
  separate `#if` before the Android attempt (never an `#elif` of it — the
  two arms must never shadow each other).
- **Writable files** (`GameConfig.cfg`, `DebugLog.txt`, saves) live under
  `GetWritableDataPath()` (macOS `~/Library/Application
  Support/<bundle id>`, iOS `Documents`). `WinSystemMacOS/IOS::
  Get_Current_Directory()` returns this path; `Debug.cpp` follows the
  Android precedent (log file under the writable path).

### Vector project additions (3 December 2026)

Merged from the master port into this project, with three changes the vector games need:

- **Working directory = writable home.** `AppleApp::Run()` `chdir`s into `GetWritableDataPath()` before
  `NSApplicationMain` / `UIApplicationMain`, so the relative `GameConfig.cfg` and `Assets/...` paths the engine and
  games use resolve there (an app started from Finder / SpringBoard otherwise runs from `/`, read-only). Mirrors
  Android's `chdir` into `internalDataPath`.
- **`bool AppleApp::InstallAssets()`** — the twin of `AndroidApp::InstallAssets`. The games open **and write** files
  by path (high scores, replays, AI history, saved games), which a signed app bundle cannot hold, so
  `AppleApp_RunEngine` (main.cpp) copies `GetBundleResourcePath()/Assets` into `GetWritableDataPath()/Assets` before
  the config loads. Incremental: a `<size> <relative path>` manifest of the last complete install is kept in
  `.cpge_assets`; a file is copied again only when the bundle's copy changed or the installed copy is missing, so
  files the player's runs rewrote survive every launch. A failed copy logs a warning and the next launch retries.
  Cost: one directory walk (a stat per file) per launch; only changed files are read.
- **Pointer bridge feeds the games.** `AppleApp_HandlePointerEvent` (main.cpp) also writes
  `VectorPlatform::g_pointer` (position, left button via `SetButton`), exactly as `HandleLinuxEvent` does, so
  `PollGameInput`, the Arcade menu and How To Play see the mouse / touch on Apple.
- `AppleApp_RunEngine` calls `CpgeSingleInstance::Acquire()` like every other entry point (the Apple arm of
  `SingleInstance.cpp` always succeeds — LaunchServices already keeps one copy of the app).
- `Metal/CMakeLists.txt` also builds `SingleInstance.cpp` and `PortableMediaPlayer.cpp` (the vector games' mp3
  player on every non-Windows platform).

### Input
### Input

Apple input needs **no framework headers** in the shared headers: the macOS
`NSEvent` local monitor and the iOS `UIKeyCommand` / `GCKeyboard` handlers
live in `AppleApp.mm`, which feeds plain integers into
`HandleMacOSKeyEvent` / `HandleIOSInputEvent` (`KeyboardHandler.h`). The
deprecated Carbon / `ApplicationServices` `CGEventTap` backend was removed
by the Metal port (2 December 2026): the tap needed the deprecated Carbon
umbrella headers, could fail without Input Monitoring permission, and its
callback mapped nothing (`PlatformKeyToKeyCode` had no macOS arm). Mouse /
trackpad on macOS arrives as `NSEvent` mouse-moved / mouse-down / mouse-up
on the `NSView`, fed into the same GUI-cursor path the Linux build uses,
honouring `backingScaleFactor` for Retina coordinates (points ≠ pixels).
Trackpad gestures (two-finger scroll, pinch) are NOT mapped to engine input
— out of scope; a trackpad behaves as a mouse. Touch on iOS goes through
the main-loop pointer path, mirroring Android's `AMOTION_EVENT` → GUI
cursor; touch is **not** a joystick (Joystick owns gamepads via
GameController). Gamepad keys are not consumed by the keyboard handler —
keep that split on Apple too.

### Window system

`WinSystemMacOS.cpp` / `WinSystemIOS.cpp` implement the same `SystemUtils`
method set as `WinSystemAndroid.cpp`, one-for-one, so shared callers
(`Configuration`, `Models`, cameras, `GUIConfigWindow`, `GUIWindows`,
renderers, `main.cpp`) compile unchanged. `HWND` carries `NSWindow*` /
`NSView*` (macOS) or `UIView*` / `CAMetalLayer*` (iOS). macOS fullscreen is
a borderless window (stub like Linux — macOS has no exclusive fullscreen);
iOS is always fullscreen. Cursor hide/show maps to `NSCursor` on macOS and
is a no-op on iOS (touch). `DestroySystemWindow` is a no-op on both (the
owner destroys). `GetWindowsVersion` returns `WINVER_UNKNOWN` on both.

## How to use it (from engine code)

```cpp
#include "AppleApp.h"   // PLATFORM_APPLE-guarded; empty on other platforms

// The Metal renderer gets its layer from here — never create one yourself:
void* layer = AppleApp::GetMetalLayer();   // CAMetalLayer*, nullptr before Run()

// Writable path for saves / config / logs:
std::string writable = AppleApp::GetWritableDataPath();

// Bundle path for read-only assets (prefer FileIO — it tries the bundle
// first, then the filesystem, with the same order as Android):
std::filesystem::path bundle = AppleApp::GetBundleResourcePath();

// Display density (points x scale = pixels) and safe areas:
float scale = AppleApp::GetContentScale();
AppleApp::SafeAreaInsets insets = AppleApp::GetSafeAreaInsets();
```

**Rules:** never call an accessor before `Run()` has created the window
(they return `nullptr` / empty / `1.0` / zero insets until then); never
release the layer or the view (owned by `AppleApp.mm`); never include an
AppKit/UIKit header from a `.cpp` — the `.mm` side owns all of it.

## Verification status (2 December 2026)

**Not yet verified on a Mac.** No macOS/iOS build has compiled, no window
has appeared, no lifecycle event has fired — all of that needs Daniel's Mac
+ Xcode (see `Docs/building-macos-system.md`, "What still needs a Mac").
What has been verified on the Linux VM (2 December 2026):

- `AppleApp.h` syntax-checks clean on the host (`clang++ -std=c++17
  -fsyntax-only`, with the engine include path) — it is a plain C++ header
  with no metal-cpp includes.
- Guard audit G1–G13: passes (see `Docs/building-macos-system.md`).
- Linux + Android re-verification after the shared-file touches: see
  `Docs/building-macos-system.md` and `ReleaseInfo.md` (2 December 2026).
