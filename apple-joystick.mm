//==============================================================================
// apple-joystick.mm — Apple GameController joystick bridge (Metal port, 2 Dec 2026)
//
// The event-feed half of the Apple joystick backend. GameController is
// ObjC-only, so it cannot live in Joystick.cpp (plain C++): this file
// registers for GCControllerDidConnectNotification /
// GCControllerDidDisconnectNotification, sets each controller's
// extendedGamepad.valueChangedHandler, and on every event feeds one plain-
// C++ snapshot to the engine's global joystick (main.cpp `js`, extern-
// declared in GamingAI.h:38) through Joystick::HandleAppleGamepadEvent /
// HandleAppleGamepadRemoved. The cache half — the per-deviceId AppleSlot
// cache and the translation into the winmm JOYINFOEX the game code already
// understands — is in Joystick.cpp / Joystick.h; this file only translates
// the GameController profile into Joystick::AppleGamepadState.
//
// Button translation (the documented mapping, Joystick.cpp gap note /
// Joystick.h AppleGamepadState): buttonA -> kPadSouth, buttonB -> kPadEast,
// buttonX -> kPadWest, buttonY -> kPadNorth, left / right shoulder ->
// kPadL1 / R1, left / right trigger -> triggerL / R 0..1 (axes, not bits),
// d-pad -> hat pair + dpadMask (bit0 up, bit1 right, bit2 down, bit3
// left), vendorName -> productName (classifies the pad on first sight;
// empty when GameController reports no name). NOT mapped — no documented
// mapping exists for them yet: buttonMenu, and the stick clicks
// (left / right thumbstick button, kPadL3 / R3). Controllers with no
// extendedGamepad profile (e.g. a micro gamepad) are skipped silently.
//
// Axis sign: GameController reports +Y when a stick is pushed UP; the
// engine's cache is down-positive like Android / winmm (up reads as
// dwYpos 0), so both thumbstick Y axes are negated here. If up / down
// ever reads inverted on a real pad, remove the two minus signs in
// AppleJoystickSnapshot — nothing else changes.
//
// Device ids: a counter assigned at connect time, stable for one
// controller while it is connected (the bridge owns the allocation, per
// the gap note). A disconnected id is never reused — the counter only
// moves forward — so a late snapshot cannot claim a removed pad's slot.
//
// Lifecycle: AppleJoystick_Start() / AppleJoystick_Stop() are called by
// the AppleApp.mm delegates (applicationDidFinishLaunching /
// didFinishLaunchingWithOptions, and applicationWillTerminate on both
// platforms) — NOT from the Joystick constructor: the global `js` is
// constructed at static-init time, before any app object or run loop
// exists, and the notifications this bridge observes are delivered on
// the main thread's run loop. Start also feeds already-connected
// controllers ([GCController controllers] posts no notification for
// those), and snapshots each pad once at connect so a pad that never
// moves still registers before the first PollControllers re-scan. Stop
// removes the observers and clears every valueChangedHandler, so no late
// callback feeds the bridge after shutdown.
//
// Threading: notifications and valueChangedHandler callbacks arrive on
// the main thread; HandleAppleGamepadEvent / HandleAppleGamepadRemoved
// take the Joystick mutex, so the feed is safe from any thread. Every
// failure here is silent (a missing pad is normal, never a dialog or
// quit — the Joystick hard-point rule); the Joystick side logs the
// detection itself.
//
// Memory management: compiled WITHOUT ARC (Metal/CMakeLists.txt sets no
// -fobjc-arc), so every alloc/init is balanced with an explicit release,
// the observer and the device-id map are file-static for the process
// lifetime, and every C entry point / callback wraps its body in an
// @autoreleasepool. The valueChangedHandler block captures only plain
// values (the device id, the product name as a std::wstring copy) — never
// the controller or the gamepad — so it cannot retain a cycle back into
// the controller that owns the handler.
//
// Deployment floor macOS 12 / iOS 15 (Daniel's decision, 2 Dec 2026):
// GCController, the connect / disconnect notifications and
// extendedGamepad.valueChangedHandler predate the floor by years. Do NOT
// add MTL4-only or macOS 26-only APIs to this file.
//==============================================================================

// Includes.h FIRST: it defines PLATFORM_IOS / PLATFORM_MACOS (via
// Platform.h, from __APPLE__ / TARGET_OS_*), and the guard below tests
// those macros — including it inside the guard would mean the guard could
// never be true and this file would compile to an empty TU on Apple.
#include "Includes.h"

#if defined(PLATFORM_IOS) || defined(PLATFORM_MACOS)

#import <TargetConditionals.h>
#import <Foundation/Foundation.h>
#import <GameController/GameController.h>

#include "Joystick.h"

#include <algorithm>            // std::clamp
#include <cstdint>
#include <string>

// The engine's global joystick (GamingAI.h:38, defined in main.cpp).
// The definition is unconditional in main.cpp, so this extern is too.
extern Joystick js;

//------------------------------------------------------------------------------
// C API (declared here; AppleApp.mm repeats these prototypes in its Apple
// arm so no extra header is needed — keep the two sides in sync).
//------------------------------------------------------------------------------
extern "C" {

void AppleJoystick_Start(void);
void AppleJoystick_Stop(void);

} // extern "C"

// The notification observer (declared here, implemented below the helpers
// that its methods call).
@interface AppleJoystickObserver : NSObject
- (void)controllerDidConnect:(NSNotification*)note;
- (void)controllerDidDisconnect:(NSNotification*)note;
@end

namespace
{

// Bridge state. The observer and the map live for the process lifetime
// (created in Start, released in Stop); the map keys are non-retained
// GCController pointers — GameController owns the controllers, this file
// must never retain one.
AppleJoystickObserver* g_observer = nil;
NSMutableDictionary* g_deviceIds = nil;    // NSValue(controller) -> NSNumber(deviceId)
int g_nextDeviceId = 1;                    // 0 is never assigned
bool g_started = false;

// UTF-8 -> std::wstring. wchar_t is 32-bit on Apple, so each decoded code
// point fits in one wchar_t; malformed bytes are skipped, never fatal.
// (Same manual decode as METALRenderer.cpp's MetalUtf8ToWide —
// std::wstring_convert is deprecated in C++17.)
std::wstring AppleJoystickWideFromUtf8(const char* utf8)
{
    std::wstring out;
    if (!utf8)
        return out;
    const unsigned char* s = reinterpret_cast<const unsigned char*>(utf8);
    while (*s)
    {
        uint32_t cp = 0;
        size_t extra = 0;
        if (*s < 0x80)
        {
            cp = *s;
            extra = 0;
        }
        else if ((*s & 0xE0) == 0xC0)
        {
            cp = *s & 0x1F;
            extra = 1;
        }
        else if ((*s & 0xF0) == 0xE0)
        {
            cp = *s & 0x0F;
            extra = 2;
        }
        else if ((*s & 0xF8) == 0xF0)
        {
            cp = *s & 0x07;
            extra = 3;
        }
        else
        {
            ++s;    // malformed lead byte: skip it
            continue;
        }
        // The read of s[i] can only ever touch the NUL terminator, never
        // past it: a short sequence fails the continuation test below and
        // the loop then ends on the terminator.
        bool ok = true;
        for (size_t i = 1; i <= extra; ++i)
        {
            if ((s[i] & 0xC0) != 0x80)
            {
                ok = false;
                break;
            }
            cp = (cp << 6) | (s[i] & 0x3F);
        }
        if (!ok)
        {
            ++s;    // truncated sequence: skip the lead byte
            continue;
        }
        out.push_back(static_cast<wchar_t>(cp));
        s += extra + 1;
    }
    return out;
}

// One GameController profile -> one plain-C++ snapshot (see the header
// comment for the mapping and the Y-axis sign).
Joystick::AppleGamepadState AppleJoystickSnapshot(GCExtendedGamepad* pad,
                                                  const std::wstring& productName)
{
    Joystick::AppleGamepadState state;
    state.productName = productName;
    state.axisX = std::clamp(pad.leftThumbstick.xAxis.value, -1.0f, 1.0f);
    state.axisY = -std::clamp(pad.leftThumbstick.yAxis.value, -1.0f, 1.0f);
    state.axisZ = std::clamp(pad.rightThumbstick.xAxis.value, -1.0f, 1.0f);
    state.axisRz = -std::clamp(pad.rightThumbstick.yAxis.value, -1.0f, 1.0f);
    state.triggerL = std::clamp(pad.leftTrigger.value, 0.0f, 1.0f);
    state.triggerR = std::clamp(pad.rightTrigger.value, 0.0f, 1.0f);
    // D-pad: the buttons are digital, so .pressed (not the analog .value)
    // decides the hat and the mask — same hat convention as Android
    // (hatY = down - up).
    const float dpadUp = pad.dpad.up.pressed ? 1.0f : 0.0f;
    const float dpadRight = pad.dpad.right.pressed ? 1.0f : 0.0f;
    const float dpadDown = pad.dpad.down.pressed ? 1.0f : 0.0f;
    const float dpadLeft = pad.dpad.left.pressed ? 1.0f : 0.0f;
    state.hatX = dpadRight - dpadLeft;
    state.hatY = dpadDown - dpadUp;
    uint32_t dpadMask = 0;
    if (pad.dpad.up.pressed) dpadMask |= 1u << 0;
    if (pad.dpad.right.pressed) dpadMask |= 1u << 1;
    if (pad.dpad.down.pressed) dpadMask |= 1u << 2;
    if (pad.dpad.left.pressed) dpadMask |= 1u << 3;
    state.dpadMask = dpadMask;
    uint32_t buttons = 0;
    if (pad.buttonA.pressed) buttons |= kPadSouth;
    if (pad.buttonB.pressed) buttons |= kPadEast;
    if (pad.buttonX.pressed) buttons |= kPadWest;
    if (pad.buttonY.pressed) buttons |= kPadNorth;
    if (pad.leftShoulder.pressed) buttons |= kPadL1;
    if (pad.rightShoulder.pressed) buttons |= kPadR1;
    state.buttonMask = buttons;
    return state;
}

// Feed one controller into the engine: claim (or reuse) its device id,
// install the value-changed handler, and send an initial snapshot so the
// pad registers even if the user never touches it.
void AppleJoystickFeedController(GCController* controller)
{
    if (!controller)
        return;
    GCExtendedGamepad* pad = controller.extendedGamepad;
    if (!pad)
        return;     // no extended profile (e.g. micro gamepad): nothing to feed
    NSValue* key = [NSValue valueWithNonretainedObject:controller];
    NSNumber* known = (NSNumber*)[g_deviceIds objectForKey:key];
    int deviceId = 0;
    if (known)
    {
        deviceId = [known intValue];
    }
    else
    {
        deviceId = g_nextDeviceId++;
        [g_deviceIds setObject:[NSNumber numberWithInt:deviceId] forKey:key];
    }
    // vendorName may be nil (empty productName -> Generic classification).
    NSString* vendorName = controller.vendorName;
    const std::wstring productName = AppleJoystickWideFromUtf8(
        vendorName ? [vendorName UTF8String] : nullptr);
    // The block captures only values (deviceId, productName) — never the
    // controller or the gamepad — so it cannot retain a cycle back into
    // the controller that owns this handler.
    pad.valueChangedHandler = ^(GCExtendedGamepad* gamepad, GCControllerElement* element) {
        (void)element;
        @autoreleasepool
        {
            if (!gamepad)
                return;
            Joystick::AppleGamepadState state = AppleJoystickSnapshot(gamepad, productName);
            js.HandleAppleGamepadEvent(deviceId, state);
        }
    };
    Joystick::AppleGamepadState state = AppleJoystickSnapshot(pad, productName);
    js.HandleAppleGamepadEvent(deviceId, state);
}

// A controller disconnected: drop its handler and clear its slot.
void AppleJoystickRemoveController(GCController* controller)
{
    if (!controller)
        return;
    NSValue* key = [NSValue valueWithNonretainedObject:controller];
    NSNumber* known = (NSNumber*)[g_deviceIds objectForKey:key];
    if (!known)
        return;     // never fed (no extended profile, or already removed)
    const int deviceId = [known intValue];
    [g_deviceIds removeObjectForKey:key];
    if (controller.extendedGamepad)
        controller.extendedGamepad.valueChangedHandler = nil;
    js.HandleAppleGamepadRemoved(deviceId);
}

} // namespace

@implementation AppleJoystickObserver

- (void)controllerDidConnect:(NSNotification*)note
{
    @autoreleasepool
    {
        AppleJoystickFeedController((GCController*)note.object);
    }
}

- (void)controllerDidDisconnect:(NSNotification*)note
{
    @autoreleasepool
    {
        AppleJoystickRemoveController((GCController*)note.object);
    }
}

- (void)dealloc
{
    [super dealloc];
}

@end

extern "C" {

void AppleJoystick_Start(void)
{
    @autoreleasepool
    {
        if (g_started)
            return;     // idempotent: the delegates call this once each
        g_deviceIds = [[NSMutableDictionary alloc] init];
        g_observer = [[AppleJoystickObserver alloc] init];
        NSNotificationCenter* centre = [NSNotificationCenter defaultCenter];
        [centre addObserver:g_observer
                   selector:@selector(controllerDidConnect:)
                       name:GCControllerDidConnectNotification
                     object:nil];
        [centre addObserver:g_observer
                   selector:@selector(controllerDidDisconnect:)
                       name:GCControllerDidDisconnectNotification
                     object:nil];
        g_started = true;
        // Pads already connected before launch post no notification, so
        // feed them now (same path as a fresh connect, above).
        for (GCController* controller in [GCController controllers])
            AppleJoystickFeedController(controller);
    }
}

void AppleJoystick_Stop(void)
{
    @autoreleasepool
    {
        if (!g_started)
            return;
        // Clear the handlers first: a late valueChanged callback after
        // the observers are gone would feed a stopped bridge.
        for (GCController* controller in [GCController controllers])
        {
            if (controller.extendedGamepad)
                controller.extendedGamepad.valueChangedHandler = nil;
        }
        [[NSNotificationCenter defaultCenter] removeObserver:g_observer];
        [g_observer release];
        g_observer = nil;
        [g_deviceIds release];
        g_deviceIds = nil;
        g_started = false;
    }
}

} // extern "C"

#endif // PLATFORM_IOS || PLATFORM_MACOS
