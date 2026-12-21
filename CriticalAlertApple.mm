// CriticalAlertApple.mm -- the macOS / iOS drawing of the alert in CriticalAlert.cpp.  Manual retain/release (no ARC), like the other .mm files.
#include <TargetConditionals.h>
#import <Foundation/Foundation.h>
#if TARGET_OS_OSX
    #import <AppKit/AppKit.h>
#else
    #import <UIKit/UIKit.h>
#endif

#if TARGET_OS_OSX

// A black, screen-filling view with the flashing red box at the top.
@interface CpgeGuruView : NSView
{
@public
    NSString* text;
    BOOL lit;
    BOOL warning;
    NSTimeInterval shownAt;
    dispatch_semaphore_t signal;            // non-null when another thread is waiting
}
- (void)blink:(NSTimer*)timer;
- (void)confirm;
@end

@implementation CpgeGuruView
- (BOOL)isFlipped { return YES; }
- (BOOL)acceptsFirstResponder { return YES; }
- (void)blink:(NSTimer*)timer { lit = !lit; [self setNeedsDisplay:YES]; }
- (void)drawRect:(NSRect)dirty
{
    const NSRect bounds = [self bounds];
    [[NSColor blackColor] setFill];
    NSRectFill(bounds);
    NSMutableParagraphStyle* style = [[[NSMutableParagraphStyle alloc] init] autorelease];
    style.alignment = NSTextAlignmentCenter;
    NSDictionary* attr = @{ NSFontAttributeName : [NSFont fontWithName:@"Menlo-Bold" size:16] ?: [NSFont boldSystemFontOfSize:16],
                            NSForegroundColorAttributeName : (warning ? [NSColor yellowColor] : [NSColor redColor]), NSParagraphStyleAttributeName : style };
    const NSRect need = [text boundingRectWithSize:NSMakeSize(bounds.size.width - 80, CGFLOAT_MAX)
                                           options:NSStringDrawingUsesLineFragmentOrigin attributes:attr];
    if (lit)
    {
        NSBezierPath* box = [NSBezierPath bezierPathWithRect:NSMakeRect(12, 12, bounds.size.width - 24, need.size.height + 32)];
        [box setLineWidth:6];
        [(warning ? [NSColor yellowColor] : [NSColor redColor]) setStroke];
        [box stroke];
    }
    [text drawWithRect:NSMakeRect(40, 28, bounds.size.width - 80, need.size.height)
               options:NSStringDrawingUsesLineFragmentOrigin attributes:attr];
}
- (void)confirm
{
    if ([NSDate timeIntervalSinceReferenceDate] - shownAt < 0.6) return;       // a press already in flight does not count
    if (signal) { dispatch_semaphore_t s = signal; signal = NULL; [[self window] orderOut:nil]; dispatch_semaphore_signal(s); }
    else [NSApp stopModal];
}
- (void)mouseDown:(NSEvent*)event { [self confirm]; }
- (void)keyDown:(NSEvent*)event
{
    const unsigned short key = [event keyCode];                                 // Return, keypad Enter, Space, Escape
    if (![event isARepeat] && (key == 36 || key == 76 || key == 49 || key == 53)) [self confirm];
}
@end

// A borderless window refuses the keyboard unless told otherwise.
@interface CpgeGuruWindow : NSWindow
@end
@implementation CpgeGuruWindow
- (BOOL)canBecomeKeyWindow { return YES; }
@end

static NSWindow* CpgeMakeAlert(NSString* text, BOOL warning, dispatch_semaphore_t signal)
{
    const NSRect screen = [[NSScreen mainScreen] frame];
    CpgeGuruWindow* window = [[CpgeGuruWindow alloc] initWithContentRect:screen styleMask:NSWindowStyleMaskBorderless
                                                                 backing:NSBackingStoreBuffered defer:NO];
    CpgeGuruView* view = [[CpgeGuruView alloc] initWithFrame:NSMakeRect(0, 0, screen.size.width, screen.size.height)];
    view->text = [text retain];
    view->lit = YES;
    view->warning = warning;
    view->shownAt = [NSDate timeIntervalSinceReferenceDate];
    view->signal = signal;
    [window setContentView:view];
    [window setLevel:NSScreenSaverWindowLevel];
    [window makeKeyAndOrderFront:nil];
    [window makeFirstResponder:view];
    [NSCursor unhide];
    NSTimer* timer = [NSTimer timerWithTimeInterval:0.7 target:view selector:@selector(blink:) userInfo:nil repeats:YES];
    [[NSRunLoop currentRunLoop] addTimer:timer forMode:NSRunLoopCommonModes];
    [view release];
    return window;                          // ordered out on confirm; a warning's window is then left hidden (one per distinct warning at most)
}

void CpgeAppleShowAlert(const char* utf8, int warning)
{
    NSString* text = [[NSString alloc] initWithUTF8String:utf8];
    if ([NSThread isMainThread])
    {
        NSWindow* window = CpgeMakeAlert(text, warning != 0, NULL);
        [NSApp runModalForWindow:window];
        [window orderOut:nil];
    }
    else
    {
        dispatch_semaphore_t signal = dispatch_semaphore_create(0);
        dispatch_async(dispatch_get_main_queue(), ^{ CpgeMakeAlert(text, warning != 0, signal); });
        dispatch_semaphore_wait(signal, DISPATCH_TIME_FOREVER);
        dispatch_release(signal);
    }
    [text release];
}

#else   // iOS

@interface CpgeGuruTarget : NSObject
{
@public
    UIWindow* window;
    UIButton* box;
    NSTimeInterval shownAt;
    dispatch_semaphore_t signal;
    BOOL done;
}
- (void)blink:(NSTimer*)timer;
- (void)confirm;
@end

@implementation CpgeGuruTarget
- (void)blink:(NSTimer*)timer { box.layer.borderWidth = box.layer.borderWidth > 0 ? 0 : 5; }
- (void)confirm
{
    if ([NSDate timeIntervalSinceReferenceDate] - shownAt < 0.6) return;
    done = YES;
    window.hidden = YES;
    if (signal) { dispatch_semaphore_t s = signal; signal = NULL; dispatch_semaphore_signal(s); }
}
@end

static CpgeGuruTarget* CpgeMakeAlert(NSString* text, BOOL warning, dispatch_semaphore_t signal)
{
    CpgeGuruTarget* target = [[CpgeGuruTarget alloc] init];                     // kept until the process ends, which follows at once
    target->signal = signal;
    target->shownAt = [NSDate timeIntervalSinceReferenceDate];

    UIWindow* window = nil;
    for (UIScene* scene in [UIApplication sharedApplication].connectedScenes)
        if ([scene isKindOfClass:[UIWindowScene class]]) { window = [[UIWindow alloc] initWithWindowScene:(UIWindowScene*)scene]; break; }
    if (!window) window = [[UIWindow alloc] initWithFrame:[UIScreen mainScreen].bounds];
    window.windowLevel = UIWindowLevelAlert + 1;
    window.backgroundColor = [UIColor blackColor];
    UIViewController* controller = [[[UIViewController alloc] init] autorelease];
    window.rootViewController = controller;

    // The whole screen confirms; the box sits at the top.
    UIColor* ink = warning ? [UIColor yellowColor] : [UIColor redColor];
    UIButton* cover = [UIButton buttonWithType:UIButtonTypeCustom];
    cover.frame = window.bounds;
    [cover addTarget:target action:@selector(confirm) forControlEvents:UIControlEventTouchUpInside];
    [controller.view addSubview:cover];

    const CGFloat width = window.bounds.size.width - 24, top = 44;
    UILabel* label = [[[UILabel alloc] initWithFrame:CGRectMake(12, 12, width - 24, 0)] autorelease];
    label.text = text;
    label.font = [UIFont fontWithName:@"Menlo-Bold" size:13];
    label.textColor = ink;
    label.textAlignment = NSTextAlignmentCenter;
    label.numberOfLines = 0;
    const CGFloat height = [label sizeThatFits:CGSizeMake(width - 24, CGFLOAT_MAX)].height;
    label.frame = CGRectMake(12, 12, width - 24, height);

    UIButton* box = [UIButton buttonWithType:UIButtonTypeCustom];
    box.frame = CGRectMake(12, top, width, height + 24);
    box.layer.borderColor = ink.CGColor;
    box.layer.borderWidth = 5;
    [box addSubview:label];
    [box addTarget:target action:@selector(confirm) forControlEvents:UIControlEventTouchUpInside];
    [controller.view addSubview:box];

    target->box = box;
    target->window = window;
    [window makeKeyAndVisible];
    if (!target->done) [NSTimer scheduledTimerWithTimeInterval:0.7 target:target selector:@selector(blink:) userInfo:nil repeats:YES];
    return target;
}

void CpgeAppleShowAlert(const char* utf8, int warning)
{
    NSString* text = [[NSString alloc] initWithUTF8String:utf8];
    if ([NSThread isMainThread])
    {
        CpgeGuruTarget* target = CpgeMakeAlert(text, warning != 0, NULL);
        while (!target->done)
            [[NSRunLoop currentRunLoop] runMode:NSDefaultRunLoopMode beforeDate:[NSDate dateWithTimeIntervalSinceNow:0.1]];
    }
    else
    {
        dispatch_semaphore_t signal = dispatch_semaphore_create(0);
        dispatch_async(dispatch_get_main_queue(), ^{ CpgeMakeAlert(text, warning != 0, signal); });
        dispatch_semaphore_wait(signal, DISPATCH_TIME_FOREVER);
        dispatch_release(signal);
    }
    [text release];
}

#endif
