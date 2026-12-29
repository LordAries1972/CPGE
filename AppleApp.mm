//==============================================================================
// AppleApp.mm — Apple application object (Metal port, 2 Dec 2026)
//
// Owns the NSApplication / UIApplication, the window / view and the
// CAMetalLayer, and spawns the engine thread. Programmatic only — no nib,
// no storyboard, no MetalKit, no MTKView (the engine creates its window
// the same way on Linux: code, not Interface Builder).
//
// Threading: AppKit/UIKit own the MAIN thread's event loop (Run() never
// returns until quit); the engine runs on its own thread, started once
// the window / layer exists, through AppleApp_RunEngine() (main.cpp).
// The engine thread never touches AppKit/UIKit directly — all UI work
// happens on the main thread (window creation, event monitors, input
// forwarding). Input crosses the boundary as plain integers:
//   - macOS keyboard: the NSEvent local monitor (own window only — no
//     accessibility / Input Monitoring permission) feeds
//     KeyboardHandler::HandleMacOSKeyEvent (public singleton, no bridge).
//   - iOS keyboard: GCKeyboard's keyChangedHandler feeds
//     KeyboardHandler::HandleIOSInputEvent (HID usages — GCKeyCode values
//     ARE USB HID usage IDs). No UIKeyCommand wiring: the software
//     keyboard generates no game key events, and GCKeyboard covers every
//     hardware keyboard on iOS 14+ (floor is iOS 15).
//   - macOS mouse / iOS touch: AppleApp_HandlePointerEvent (main.cpp,
//     Apple arm) updates the engine pointer state + GUI.
//
// Quit flow: the game quits by setting g_cpgeQuitRequested (Platform.h),
// the main loop exits RunEngine, and the engine thread terminates the app
// on the main thread ([NSApp terminate:] / exit(0) on iOS). The user
// quitting first (window close, Cmd-Q) sets the same flag and defers the
// termination (applicationShouldTerminate returns NSTerminateCancel while
// the engine runs); if the engine is stuck the user can still force-quit.
//
// Memory management: compiled WITHOUT ARC (Metal/CMakeLists.txt sets no
// -fobjc-arc), so every alloc/init/new/copy is balanced with an explicit
// release, and the long-lived objects (delegate, window, monitor id) are
// kept in file-static globals for the process lifetime.
//
// Deployment floor macOS 12 / iOS 15 (Daniel's decision, 2 Dec 2026):
// everything here predates the floor (NSApplicationMain, GCKeyboard
// iOS 14, CAMetalLayer). Do NOT add MTL4-only or macOS 26-only APIs.
//==============================================================================

// Includes.h FIRST (via AppleApp.h): it defines PLATFORM_IOS /
// PLATFORM_MACOS (via Platform.h, from __APPLE__ / TARGET_OS_*), and the
// guard below tests those macros — including it inside the guard (as this
// file did before) meant the guard could never be true, so the whole file
// compiled to an empty TU on Apple and AppleApp::Run was missing at link.
// The include must stay above the guard.
#include "AppleApp.h"

#if defined(PLATFORM_IOS) || defined(PLATFORM_MACOS)

#import <TargetConditionals.h>
#import <Foundation/Foundation.h>
#import <QuartzCore/QuartzCore.h>

#if TARGET_OS_OSX
#import <AppKit/AppKit.h>
#elif TARGET_OS_IOS
#import <UIKit/UIKit.h>
#import <GameController/GameController.h>
#endif

#include "Configuration.h"      // config (resolution for the window)
#include "KeyboardHandler.h"    // KeyboardHandler::GetInstance()

#include <cstdlib>              // exit() (iOS engine-thread termination)
#include <filesystem>           // InstallAssets: bundle Assets/ -> writable home
#include <fstream>              // InstallAssets: the .cpge_assets manifest
#include <set>                  // InstallAssets: lines of the previous install
#include <string>
#include <thread>
#include <unistd.h>             // chdir (Run: the writable home is the working directory)

// Bridges implemented in main.cpp (Apple arm).
extern "C" int AppleApp_RunEngine(void* metalLayer);
extern "C" void AppleApp_HandlePointerEvent(float x, float y, int32_t action);
extern "C" void AppleApp_HandleTouchEvent(int32_t id, float x, float y, int32_t action);   // iOS: one finger (main.cpp)
extern "C" void AppleApp_HandleWheel(float deltaY, int32_t precise);   // macOS: wheel / trackpad scroll (main.cpp)
extern "C" void AppleApp_SetPointerSpace(float width, float height);   // the view's size in the pointer's pixels (Render Angle mapping)

// Bridge implemented in apple-joystick.mm (Apple arm) — plain-C entry
// points, same pattern as the main.cpp bridges above. Start registers
// the GCController connect / disconnect observers and feeds
// already-connected pads; Stop removes the observers and clears the
// value-changed handlers.
extern "C" void AppleJoystick_Start(void);
extern "C" void AppleJoystick_Stop(void);

namespace
{
    // Long-lived app state. The layer / view are owned by the window /
    // view hierarchy; these are non-owning pointers to them (the renderer
    // must not release the layer).
    void* g_metalLayer = nullptr;
    void* g_nativeView = nullptr;
    float g_contentScale = 1.0f;
    AppleApp::SafeAreaInsets g_safeArea;
    std::string g_writableDataPath;   // cached (created on first access)
#if TARGET_OS_OSX
    void* g_mainWindow = nullptr;     // NSWindow* (macOS only, non-owning)
#endif

    // Engine-thread liveness: set when the thread is spawned, cleared when
    // AppleApp_RunEngine returns. applicationShouldTerminate consults it.
    std::atomic<bool> g_engineRunning{ false };

    // Spawn the engine thread with the layer. The layer already exists
    // (the window is created before this is called), so no wait is needed.
    void SpawnEngineThread()
    {
        g_engineRunning.store(true);
        void* layer = g_metalLayer;
        std::thread engineThread([layer]() {
            const int rc = AppleApp_RunEngine(layer);
            (void)rc;
            g_engineRunning.store(false);
            // RunEngine returned (quit requested or fatal): terminate the
            // app on the main thread. iOS has no [NSApp terminate:], so
            // the process exits there (the user cannot "quit" an iOS app
            // any other way — the Home gesture suspends it instead).
            dispatch_async(dispatch_get_main_queue(), ^{
#if TARGET_OS_OSX
                [[NSApplication sharedApplication] terminate:nil];
#elif TARGET_OS_IOS
                exit(0);
#endif
            });
        });
        engineThread.detach();
    }

    // Modifier bits shared by the macOS and iOS key paths (see
    // KeyboardHandler.h: kAppleModifier*): Command/GUI 0x01, Shift 0x02,
    // Option/Alt 0x04, Control 0x08.
    uint32_t AppleModifierBits(bool command, bool shift, bool option, bool control)
    {
        uint32_t bits = 0;
        if (command) bits |= KeyboardHandler::kAppleModifierCommand;
        if (shift)   bits |= KeyboardHandler::kAppleModifierShift;
        if (option)  bits |= KeyboardHandler::kAppleModifierOption;
        if (control) bits |= KeyboardHandler::kAppleModifierControl;
        return bits;
    }
} // namespace

namespace AppleApp
{

int Run(int argc, char* argv[])
{
    // The engine and the vector games use RELATIVE paths ("GameConfig.cfg", "Assets/...") and write next to them, but an app
    // started from Finder / SpringBoard runs with "/" (read-only) as its working directory.  Make the writable home the working
    // directory before anything loads (applicationDidFinishLaunching reads GameConfig.cfg on this thread), mirroring Android's
    // chdir into internalDataPath.  A failed chdir is logged by the first failed write; the engine still starts.
    {
        const std::string home = GetWritableDataPath();
        if (!home.empty())
            (void)chdir(home.c_str());
    }
#if TARGET_OS_OSX
    // NSApplicationMain creates the app, runs the event loop on this
    // (main) thread and returns only at quit. The delegate (below) builds
    // the window, installs the input monitors and spawns the engine.
    return NSApplicationMain(argc, (const char**)argv);
#elif TARGET_OS_IOS
    // nil principal class = UIApplication; the delegate class name is
    // passed as a string so no header reference is needed here.
    return UIApplicationMain(argc, argv, nil, @"CPGEAppDelegate");
#endif
}

void* GetMetalLayer()
{
    return g_metalLayer;
}

void* GetNativeView()
{
    return g_nativeView;
}

std::string GetExecutableDir()
{
    @autoreleasepool
    {
        NSString* exePath = [[NSBundle mainBundle] executablePath];
        if (!exePath)
            return std::string();
        NSString* dir = [exePath stringByDeletingLastPathComponent];
        return dir ? std::string([dir UTF8String]) : std::string();
    }
}

std::filesystem::path GetBundleResourcePath()
{
    @autoreleasepool
    {
        NSString* resPath = [[NSBundle mainBundle] resourcePath];
        if (!resPath)
            return std::filesystem::path();
        return std::filesystem::path([resPath UTF8String]);
    }
}

std::string GetWritableDataPath()
{
    if (!g_writableDataPath.empty())
        return g_writableDataPath;
    @autoreleasepool
    {
        NSString* path = nil;
#if TARGET_OS_OSX
        // ~/Library/Application Support/<bundle id> (created on demand).
        NSArray* dirs = NSSearchPathForDirectoriesInDomains(
            NSApplicationSupportDirectory, NSUserDomainMask, YES);
        NSString* base = [dirs firstObject];
        NSString* bundleId = [[NSBundle mainBundle] bundleIdentifier];
        if (!bundleId)
            bundleId = @"com.ultimanium.cpge";
        path = [base stringByAppendingPathComponent:bundleId];
        NSError* error = nil;
        [[NSFileManager defaultManager] createDirectoryAtPath:path
            withIntermediateDirectories:YES attributes:nil error:&error];
        // A failed create is not fatal here (the engine logs the failure
        // when it first tries to write); the path is still returned.
#elif TARGET_OS_IOS
        // The Documents directory (backed up, writable, per-app).
        NSArray* dirs = NSSearchPathForDirectoriesInDomains(
            NSDocumentDirectory, NSUserDomainMask, YES);
        path = [dirs firstObject];
#endif
        g_writableDataPath = path ? std::string([path UTF8String]) : std::string();
        return g_writableDataPath;
    }
}

bool InstallAssets()
{
    namespace fs = std::filesystem;
    const std::string home = GetWritableDataPath();
    const fs::path source = GetBundleResourcePath() / "Assets";
    std::error_code error;
    if (home.empty() || !fs::is_directory(source, error))
        return false;
    const fs::path target = fs::path(home) / "Assets";
    const fs::path stamp = fs::path(home) / ".cpge_assets";

    std::set<std::string> installed;                    // the lines of the previous successful install
    {
        std::ifstream old(stamp);
        for (std::string line; std::getline(old, line); ) installed.insert(line);
    }

    // PERFORMANCE: one directory walk (a stat per file, no reads) on every launch; only new or changed files are copied, so an
    // unchanged bundle costs a few milliseconds.  The manifest string is built once and written once.
    std::string manifest;
    bool ok = true;
    fs::recursive_directory_iterator it(source, fs::directory_options::skip_permission_denied, error), end;
    if (error) return false;
    for (; it != end; it.increment(error))
    {
        if (error) { ok = false; break; }
        std::error_code entryError;
        if (!it->is_regular_file(entryError)) continue;
        const std::string rel = it->path().lexically_relative(source).generic_string();
        const std::string line = std::to_string(it->file_size(entryError)) + " " + rel;
        manifest += line;
        manifest += '\n';
        const fs::path dest = target / rel;
        if (installed.count(line) && fs::exists(dest, entryError)) continue;   // unchanged in the bundle: keep the player's copy
        fs::create_directories(dest.parent_path(), entryError);
        if (!fs::copy_file(it->path(), dest, fs::copy_options::overwrite_existing, entryError))
        {
            ok = false;
            fs::remove(dest, entryError);              // never leave a half-written file behind
        }
    }

    // Record the manifest only after a complete install, so a failed one is retried on the next launch.
    if (ok) std::ofstream(stamp, std::ios::binary | std::ios::trunc) << manifest;
    return ok;
}

float GetContentScale()
{
    return g_contentScale;
}

SafeAreaInsets GetSafeAreaInsets()
{
    return g_safeArea;
}

bool IsWindowMinimized()
{
#if TARGET_OS_OSX
    if (!g_mainWindow)
        return false;
    return [(NSWindow*)g_mainWindow isMiniaturized] ? true : false;
#else
    return false;
#endif
}

void CenterWindow()
{
#if TARGET_OS_OSX
    if (g_mainWindow)
        [(NSWindow*)g_mainWindow center];
#endif
}

} // namespace AppleApp

//==============================================================================
// macOS
//==============================================================================
#if TARGET_OS_OSX

// View whose backing layer IS the CAMetalLayer. The renderer configures
// the layer (device, pixel format, drawable size) in
// macos-metal-render.cpp; this class only guarantees the layer's type.
@interface CPGEView : NSView
@end

@implementation CPGEView

- (CALayer*)makeBackingLayer
{
    return [CAMetalLayer layer];
}

- (BOOL)acceptsFirstResponder
{
    return YES;
}

- (BOOL)canBecomeKeyView
{
    return YES;
}

@end

// App delegate: builds the window, installs the input monitors, spawns
// the engine thread, and defers termination until the engine has exited.
@interface CPGEAppDelegate : NSObject <NSApplicationDelegate, NSWindowDelegate>
{
    NSWindow* _window;          // retained (releasedWhenClosed = NO)
    id _eventMonitor;           // retained (removed at termination)
    NSEventModifierFlags _prevFlags;  // for flagsChanged diffing
}
@end

@implementation CPGEAppDelegate

- (void)applicationDidFinishLaunching:(NSNotification*)notification
{
    (void)notification;
    @autoreleasepool
    {
        // The window size comes from the config (the engine forbids
        // resizing — the window is created at the configured resolution).
        // loadConfig() is idempotent: the engine thread loads the same
        // file again in AppleApp_RunEngine.
        config.loadConfig();
        int width = config.myConfig.resolutionWidth;
        int height = config.myConfig.resolutionHeight;
        if (width <= 0) width = 800;
        if (height <= 0) height = 600;

        NSRect frame = NSMakeRect(0, 0, width, height);
        NSWindow* window = [[NSWindow alloc]
            initWithContentRect:frame
                      styleMask:(NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                                 NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable)
                        backing:NSBackingStoreBuffered
                          defer:NO];
        [window setReleasedWhenClosed:NO];
        NSString* title = [[NSBundle mainBundle] objectForInfoDictionaryKey:@"CFBundleName"];
        [window setTitle:(title && [title length] > 0) ? title : @"CPGE"];
        [window setDelegate:self];

        CPGEView* view = [[CPGEView alloc] initWithFrame:frame];
        [view setWantsLayer:YES];
        [window setContentView:view];

        // The layer is the view's backing layer (makeBackingLayer).
        CAMetalLayer* layer = (CAMetalLayer*)[view layer];
        g_nativeView = (void*)view;
        g_metalLayer = (void*)layer;
        g_contentScale = (float)[window backingScaleFactor];
        if ([layer respondsToSelector:@selector(setContentsScale:)])
            [layer setContentsScale:[window backingScaleFactor]];

        [window center];
        [window makeKeyAndOrderFront:nil];
        [view release];

        _window = window;  // kept for the process lifetime
        g_mainWindow = (void*)window;  // for AppleApp::IsWindowMinimized / CenterWindow

        [self installEventMonitors];
        // GameController pads: start the joystick bridge before the
        // engine thread, so a pad connected at launch is fed before the
        // first PollControllers re-scan (apple-joystick.mm). The bridge
        // is started here — not from the Joystick constructor — because
        // the global `js` is constructed at static-init time, before any
        // app object or run loop exists to deliver the notifications.
        AppleJoystick_Start();
        SpawnEngineThread();
    }
}

- (void)installEventMonitors
{
    // One local monitor for keyboard + mouse (own window only — no
    // accessibility / Input Monitoring permission, unlike the old
    // CGEventTap backend). The monitor sees every event for the app and
    // returns it unmodified so the responder chain still gets it
    // (Cmd-Q and the menu bar keep working). The block captures self
    // (no __weak: this file is compiled without ARC, and the delegate
    // lives for the process lifetime anyway — the cycle is broken at
    // termination by removeMonitor:).
    _eventMonitor = [[NSEvent
        addLocalMonitorForEventsMatchingMask:
            (NSEventMaskKeyDown | NSEventMaskKeyUp | NSEventMaskFlagsChanged |
             NSEventMaskLeftMouseDown | NSEventMaskLeftMouseUp |
             NSEventMaskLeftMouseDragged | NSEventMaskMouseMoved | NSEventMaskScrollWheel)
        handler:^NSEvent* (NSEvent* event) {
            [self handleEvent:event];
            return event;
        }] retain];
    _prevFlags = 0;
}

- (void)handleEvent:(NSEvent*)event
{
    switch ([event type])
    {
        case NSEventTypeKeyDown:
        case NSEventTypeKeyUp:
        {
            const bool isDown = ([event type] == NSEventTypeKeyDown);
            const uint32_t modifiers = AppleModifierBits(
                ([event modifierFlags] & NSEventModifierFlagCommand) != 0,
                ([event modifierFlags] & NSEventModifierFlagShift) != 0,
                ([event modifierFlags] & NSEventModifierFlagOption) != 0,
                ([event modifierFlags] & NSEventModifierFlagControl) != 0);
            // NSEvent auto-repeat delivers repeated down events;
            // HandleKeyDown counts only fresh presses unless key repeat
            // is enabled, so repeats pass through untouched.
            KeyboardHandler::GetInstance().HandleMacOSKeyEvent(
                (uint32_t)[event keyCode], isDown, modifiers);
            break;
        }
        case NSEventTypeFlagsChanged:
        {
            // Modifier keys (Shift / Control / Option / Command) never
            // generate keyDown/keyUp — only flagsChanged. Diff against
            // the previous flags and synthesise down/up for each changed
            // modifier. flagsChanged does not distinguish left from
            // right, so the left key codes are used (0x38 Shift, 0x3B
            // Control, 0x3A Option, 0x37 Command).
            const NSEventModifierFlags current = [event modifierFlags];
            const NSEventModifierFlags changed = current ^ _prevFlags;
            _prevFlags = current;
            struct { NSEventModifierFlags flag; uint32_t keyCode; bool command; bool shift; bool option; bool control; } mods[] = {
                { NSEventModifierFlagShift,   0x38, false, true,  false, false },
                { NSEventModifierFlagControl, 0x3B, false, false, false, true  },
                { NSEventModifierFlagOption,  0x3A, false, false, true,  false },
                { NSEventModifierFlagCommand, 0x37, true,  false, false, false },
            };
            for (size_t i = 0; i < sizeof(mods) / sizeof(mods[0]); ++i)
            {
                if ((changed & mods[i].flag) == 0)
                    continue;
                const bool isDown = (current & mods[i].flag) != 0;
                const uint32_t modifiers = AppleModifierBits(
                    (current & NSEventModifierFlagCommand) != 0,
                    (current & NSEventModifierFlagShift) != 0,
                    (current & NSEventModifierFlagOption) != 0,
                    (current & NSEventModifierFlagControl) != 0);
                KeyboardHandler::GetInstance().HandleMacOSKeyEvent(
                    mods[i].keyCode, isDown, modifiers);
            }
            break;
        }
        case NSEventTypeScrollWheel:
        {
            // Mouse wheel / trackpad scroll -> the games' wheel (card-game zoom, RTS zoom, lists).  Normalised so scrolling UP is positive whatever the
            // "natural scrolling" setting is; a trackpad reports fine pixel deltas, which main.cpp turns back into whole notches.
            float dy = (float)[event scrollingDeltaY];
            if ([event isDirectionInvertedFromDevice])
                dy = -dy;
            AppleApp_HandleWheel(dy, [event hasPreciseScrollingDeltas] ? 1 : 0);
            break;
        }
        case NSEventTypeLeftMouseDown:
        case NSEventTypeLeftMouseUp:
        case NSEventTypeLeftMouseDragged:
        case NSEventTypeMouseMoved:
        {
            // locationInWindow is in window points, origin bottom-left;
            // the engine wants pixels, origin top-left (Windows/Linux
            // convention). Convert through the view, flip Y, scale by
            // the backing factor (Retina points -> pixels).
            NSView* view = (NSView*)g_nativeView;
            if (!view)
                break;
            NSPoint inView = [view convertPoint:[event locationInWindow] fromView:nil];
            const CGFloat scale = [[view window] backingScaleFactor];
            const float x = (float)(inView.x * scale);
            const float y = (float)((view.bounds.size.height - inView.y) * scale);
            AppleApp_SetPointerSpace((float)(view.bounds.size.width * scale), (float)(view.bounds.size.height * scale));   // pointer pixel space for the Render Angle mapping
            int32_t action = 2;  // move
            if ([event type] == NSEventTypeLeftMouseDown) action = 0;
            else if ([event type] == NSEventTypeLeftMouseUp) action = 1;
            AppleApp_HandlePointerEvent(x, y, action);
            break;
        }
        default:
            break;
    }
}

- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication*)sender
{
    (void)sender;
    // Closing the window quits the game (the engine's quit path runs
    // through applicationShouldTerminate below).
    return YES;
}

- (NSApplicationTerminateReply)applicationShouldTerminate:(NSApplication*)sender
{
    (void)sender;
    if (g_engineRunning.load())
    {
        // The engine thread owns the shutdown (it terminates the app
        // when RunEngine returns). Set the quit flag and defer; the
        // user can still force-quit if the engine is stuck.
        g_cpgeQuitRequested.store(true);
        return NSTerminateCancel;
    }
    return NSTerminateNow;
}

- (void)applicationWillTerminate:(NSNotification*)notification
{
    (void)notification;
    g_cpgeQuitRequested.store(true);
    AppleJoystick_Stop();
    if (_eventMonitor)
    {
        [NSEvent removeMonitor:_eventMonitor];
        [_eventMonitor release];
        _eventMonitor = nil;
    }
}

- (void)windowWillClose:(NSNotification*)notification
{
    (void)notification;
    // Closing the window is a quit request (see
    // applicationShouldTerminateAfterLastWindowClosed).
    g_cpgeQuitRequested.store(true);
}

- (void)windowDidChangeBackingProperties:(NSNotification*)notification
{
    (void)notification;
    // Retina <-> non-Retina move (or a display change): keep the scale
    // and the layer's contentsScale in step so mouse coordinates and
    // drawable sizes stay in pixels.
    if (!_window)
        return;
    g_contentScale = (float)[_window backingScaleFactor];
    CAMetalLayer* layer = (CAMetalLayer*)g_metalLayer;
    if (layer && [layer respondsToSelector:@selector(setContentsScale:)])
        [layer setContentsScale:[_window backingScaleFactor]];
}

@end

//==============================================================================
// iOS
//==============================================================================
#elif TARGET_OS_IOS

// View whose layer IS the CAMetalLayer (the +layerClass pattern — the
// renderer configures the layer in ios-metal-render.cpp).
@interface CPGEView : UIView
@end

@implementation CPGEView

+ (Class)layerClass
{
    return [CAMetalLayer class];
}

@end

// View controller: owns the view, the touch handling, the GCKeyboard
// wiring and the safe-area reporting. Landscape only (the plist lock is
// in Metal/CMakeLists.txt: UISupportedInterfaceOrientations landscape).
@interface CPGEViewController : UIViewController
@end

@implementation CPGEViewController

- (void)loadView
{
    self.view = [[[CPGEView alloc] initWithFrame:[[UIScreen mainScreen] bounds]] autorelease];
    self.view.multipleTouchEnabled = YES;                // the pad needs several fingers at once (stick + buttons, pinch)
}

- (void)viewDidLoad
{
    [super viewDidLoad];
    CAMetalLayer* layer = (CAMetalLayer*)self.view.layer;
    g_nativeView = (void*)self.view;
    g_metalLayer = (void*)layer;
    g_contentScale = (float)[UIScreen mainScreen].scale;
    [layer setContentsScale:[UIScreen mainScreen].scale];
    [self updateSafeArea];
    [self installKeyboardHandler];
    // A keyboard attached later (Bluetooth) needs the handler too.
    [[NSNotificationCenter defaultCenter]
        addObserver:self
           selector:@selector(installKeyboardHandler)
               name:GCKeyboardDidConnectNotification
             object:nil];
}

- (void)viewSafeAreaInsetsDidChange
{
    [super viewSafeAreaInsetsDidChange];
    [self updateSafeArea];
}

- (void)updateSafeArea
{
    UIEdgeInsets insets = self.view.safeAreaInsets;
    g_safeArea.top = (float)insets.top;
    g_safeArea.bottom = (float)insets.bottom;
    g_safeArea.left = (float)insets.left;
    g_safeArea.right = (float)insets.right;
}

- (BOOL)prefersStatusBarHidden
{
    return YES;
}

- (BOOL)shouldAutorotate
{
    return YES;
}

- (UIInterfaceOrientationMask)supportedInterfaceOrientations
{
    return UIInterfaceOrientationMaskLandscape;
}

- (UIRectEdge)preferredScreenEdgesDeferringSystemGestures
{
    return UIRectEdgeAll;
}

// GCKeyboard: every hardware-keyboard key arrives as its USB HID usage
// ID (GCKeyCode values ARE the HID usages — 0x04-0x1D letters, 0x1E-0x27
// digits, 0x28 Enter, 0x29 Escape, 0x2A Backspace, 0x2B Tab, 0x2C Space,
// 0x4F-0x52 arrows, 0xE0-0xE7 modifiers). Modifier state is tracked
// here because GCKeyboard reports no NSEvent-style modifier flags.
- (void)installKeyboardHandler
{
    GCKeyboard* keyboard = [GCKeyboard coalescedKeyboard];
    if (!keyboard)
        return;
    keyboard.keyboardInput.keyChangedHandler =
        ^(GCKeyboardInput* input, GCControllerButtonInput* key, GCKeyCode keyCode, BOOL pressed) {
            (void)input;
            (void)key;
            // Track the modifier set (0xE0-0xE7) so combos see the
            // modifiers that are physically down.
            static uint32_t pressedModifiers = 0;
            if (keyCode >= 0xE0 && keyCode <= 0xE7)
            {
                const uint32_t bit = 1u << (keyCode - 0xE0);
                if (pressed)
                    pressedModifiers |= bit;
                else
                    pressedModifiers &= ~bit;
            }
            const uint32_t modifiers = AppleModifierBits(
                (pressedModifiers & ((1u << 3) | (1u << 7))) != 0,  // GUI 0xE3 / 0xE7
                (pressedModifiers & ((1u << 1) | (1u << 5))) != 0,  // Shift 0xE1 / 0xE5
                (pressedModifiers & ((1u << 2) | (1u << 6))) != 0,  // Alt 0xE2 / 0xE6
                (pressedModifiers & ((1u << 0) | (1u << 4))) != 0); // Ctrl 0xE0 / 0xE4
            KeyboardHandler::GetInstance().HandleIOSInputEvent(
                (int32_t)keyCode, pressed ? true : false, modifiers);
        };
}

// Touch: EVERY finger in the set is reported (the on-screen pad needs the stick, the buttons and pinch at the same time); the engine decides
// which one drives the GUI cursor (AppleApp_HandleTouchEvent, main.cpp).  UIKit coordinates are already top-left origin in points; scale to
// pixels.  A UITouch object lives from touchesBegan to touchesEnded / Cancelled, so its address is a stable finger id (no allocation).
- (void)handleTouches:(NSSet<UITouch*>*)touches action:(int32_t)action
{
    const float scale = g_contentScale;
    for (UITouch* touch in touches)
    {
        const CGPoint p = [touch locationInView:self.view];
        const int32_t fingerId = (int32_t)(((uintptr_t)touch >> 4) & 0x3fffffff);
        AppleApp_HandleTouchEvent(fingerId, (float)p.x * scale, (float)p.y * scale, action);
    }
}

- (void)touchesBegan:(NSSet<UITouch*>*)touches withEvent:(UIEvent*)event
{
    (void)event;
    [self handleTouches:touches action:0];
}

- (void)touchesMoved:(NSSet<UITouch*>*)touches withEvent:(UIEvent*)event
{
    (void)event;
    [self handleTouches:touches action:2];
}

- (void)touchesEnded:(NSSet<UITouch*>*)touches withEvent:(UIEvent*)event
{
    (void)event;
    [self handleTouches:touches action:1];
}

- (void)touchesCancelled:(NSSet<UITouch*>*)touches withEvent:(UIEvent*)event
{
    (void)event;
    [self handleTouches:touches action:1];
}

- (void)dealloc
{
    [[NSNotificationCenter defaultCenter] removeObserver:self];
    [super dealloc];
}

@end

// App delegate: builds the window, spawns the engine thread.
@interface CPGEAppDelegate : UIResponder <UIApplicationDelegate>
@property (nonatomic, retain) UIWindow* window;
@property (nonatomic, retain) CPGEViewController* viewController;
@end

@implementation CPGEAppDelegate

@synthesize window = _window;
@synthesize viewController = _viewController;

- (BOOL)application:(UIApplication*)application
    didFinishLaunchingWithOptions:(NSDictionary*)launchOptions
{
    (void)application;
    (void)launchOptions;
    @autoreleasepool
    {
        // The config is loaded on the engine thread (AppleApp_RunEngine);
        // the window is fullscreen, so no size is needed up front.
        UIWindow* window = [[UIWindow alloc] initWithFrame:[[UIScreen mainScreen] bounds]];
        CPGEViewController* vc = [[CPGEViewController alloc] init];
        window.rootViewController = vc;
        [window makeKeyAndVisible];
        self.window = window;
        self.viewController = vc;
        [window release];
        [vc release];
        // GameController pads (see the macOS delegate above).
        AppleJoystick_Start();
        SpawnEngineThread();
    }
    return YES;
}

- (void)applicationDidEnterBackground:(UIApplication*)application
{
    (void)application;
    // No engine action: iOS suspends the process, the renderer idles on
    // nil drawables (METAL_RenderFrame.cpp sleeps 1 ms and retries), and
    // the engine resumes on foreground. Movie audio stops with the
    // process; the wall-clock master re-anchors on the next Play().
}

- (void)applicationWillTerminate:(UIApplication*)application
{
    (void)application;
    g_cpgeQuitRequested.store(true);
    AppleJoystick_Stop();
}

- (void)dealloc
{
    [_window release];
    [_viewController release];
    [super dealloc];
}

@end

#endif // TARGET_OS_OSX / TARGET_OS_IOS

#endif // PLATFORM_IOS || PLATFORM_MACOS
