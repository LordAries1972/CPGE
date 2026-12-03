// ----------------------------------------------------------------------------------------------
// AppleApp.h -- shared access to the Apple application state (macOS + iOS).
//
// Apple-only: on every other platform this header declares nothing. The
// app object is owned by AppleApp.mm, which runs NSApplicationMain (macOS)
// / UIApplicationMain (iOS) on the main thread and spawns the engine thread
// (AppleApp_RunEngine, main.cpp) once the window / CAMetalLayer exists.
// FileIO (bundle assets), WinSystemMacOS / WinSystemIOS (writable path,
// window size, display scale), the Metal renderer (bundle resource path,
// shader lookup) and the model loader (bundle texture lookup) all read it
// through here instead of keeping their own copies of the app state.
//
// Mirrors AndroidApp.h (same accessor-namespace shape), converted to Apple:
// android_app -> the NSApplication / UIApplication + NSWindow / UIWindow,
// AAssetManager -> NSBundle, internalDataPath -> the app-support /
// Documents directory. The CAMetalLayer is the swapchain surface (the
// engine's HWND on Apple — see Platform.h).
// ----------------------------------------------------------------------------------------------
#pragma once

// Includes.h first: it defines PLATFORM_MACOS / PLATFORM_IOS (via
// Platform.h), and the guard below tests those macros — including it
// inside the guard meant the guard was always false in a TU that had not
// already included Includes.h (the AndroidApp.cpp empty-file failure,
// Vulkan Android build 6).
#include "Includes.h"

#if defined(PLATFORM_APPLE)

#include <filesystem>
#include <string>

namespace AppleApp
{

// Run the application: creates the window / view / CAMetalLayer, spawns
// the engine thread, then runs NSApplicationMain (macOS) /
// UIApplicationMain (iOS) on the calling (main) thread. Returns only at
// quit (the process exit code). Called once by main() (main.cpp, Apple
// arm). argc/argv are passed through to the platform main function.
int Run(int argc, char* argv[]);

// The CAMetalLayer the renderer draws into, or nullptr before the window
// is created (and again after it is destroyed). The layer is owned by
// AppleApp.mm (it is the view's layer); the renderer must not release it.
void* GetMetalLayer();

// The native view (NSView* on macOS, UIView* on iOS) that hosts the
// layer, or nullptr before the window is created. Owned by AppleApp.mm.
void* GetNativeView();

// Directory of the executable (macOS: Contents/MacOS; iOS: the .app
// directory) — empty before Run(). The pre-compiled .metallib files live
// beside the executable when Xcode was present at build time.
std::string GetExecutableDir();

// Bundle resource directory (macOS: Contents/Resources; iOS: the .app
// directory) — empty before Run(). The .metal shader sources and the
// Assets/ tree are staged here (Metal/CMakeLists.txt).
std::filesystem::path GetBundleResourcePath();

// Writable directory for the app (macOS: ~/Library/Application
// Support/<bundle id>; iOS: the Documents directory) — empty before
// Run(). This is where GameConfig.cfg, DebugLog.txt and saves live;
// read-only game data comes from the bundle instead.
std::string GetWritableDataPath();

// Copies the bundle's Assets/ tree (GetBundleResourcePath()/Assets, staged by
// Metal/CMakeLists.txt) into GetWritableDataPath()/Assets - the Apple twin of
// AndroidApp::InstallAssets.  The vector games open and WRITE files by path
// under the working directory (high scores, replays, AI history, saved games),
// which a signed, read-only app bundle cannot hold, so the engine runs from the
// writable copy.  Incremental: a "<size> <relative path>" manifest of the last
// complete install is kept in .cpge_assets; a file is copied again only when
// the bundle's copy changed or the installed one is missing, so files the
// player's runs have rewritten survive every launch.  Called on the engine
// thread by AppleApp_RunEngine (main.cpp) before anything opens an asset.
// Returns false if any file could not be copied (the next launch retries).
bool InstallAssets();

// Content scale factor of the display the window is on (macOS:
// backingScaleFactor, 1.0 or 2.0 on Retina; iOS: UIScreen.scale, 2.0 or
// 3.0). 1.0 before Run() or when the window has no screen yet. Points x
// scale = pixels.
float GetContentScale();

// Safe-area insets in points (iOS: the notch / Dynamic Island / home
// indicator region; macOS: always zero — AppKit windows have no safe
// area). The engine renders fullscreen and does NOT shift the GUI frame
// in v1 (Metal port, 2 Dec 2026): shifting the whole frame would desync
// touch coordinates from the GUI layout and cut the bottom of the HUD,
// and shifting only the top bar needs GUI-layout surgery that belongs in
// the GUI system, not the platform layer. The insets are exposed here so
// the game / GUI code can keep critical HUD out of them later.
struct SafeAreaInsets
{
    float top = 0.0f;
    float bottom = 0.0f;
    float left = 0.0f;
    float right = 0.0f;
};
SafeAreaInsets GetSafeAreaInsets();

// Whether the main window is minimised (macOS: NSWindow miniaturized;
// iOS: always false — iOS apps have no minimised state). Used by
// WinSystemMacOS (SystemUtils::IsWindowMinimized) so the .cpp window
// system never has to call AppKit itself.
bool IsWindowMinimized();

// Centre the main window on its screen (macOS only; no-op on iOS —
// the app is fullscreen there). Used by WinSystemMacOS
// (SystemUtils::CenterSystemWindow).
void CenterWindow();

} // namespace AppleApp

#endif // PLATFORM_APPLE
