#import <AppKit/AppKit.h>
#include <SDL3/SDL_video.h>

void plat_apply_dark_appearance_macos(void)
{
    if (@available(macOS 10.14, *)) {
        if (![NSApp.appearance.name isEqualToString:NSAppearanceNameDarkAqua])
            NSApp.appearance = [NSAppearance appearanceNamed:NSAppearanceNameDarkAqua];
    }
}

static NSWindow *native_window(SDL_Window *window)
{
    if (!window) return nil;
    const SDL_PropertiesID properties = SDL_GetWindowProperties(window);
    if (!properties) return nil;
    return (__bridge NSWindow *)SDL_GetPointerProperty(
        properties, SDL_PROP_WINDOW_COCOA_WINDOW_POINTER, NULL);
}

void plat_dialog_prepare_macos(SDL_Window *sdl_window, SDL_Window *owner)
{
    NSWindow *parent = native_window(owner);
    if (!parent) return;
    const NSWindowCollectionBehavior auxiliary = NSWindowCollectionBehaviorFullScreenAuxiliary;
    if (!(SDL_GetWindowFlags(owner) & SDL_WINDOW_FULLSCREEN) &&
        !(parent.collectionBehavior & auxiliary)) return;
    NSWindow *window = native_window(sdl_window);
    window.collectionBehavior = (window.collectionBehavior & ~(NSWindowCollectionBehaviorFullScreenPrimary |
                                 NSWindowCollectionBehaviorCanJoinAllSpaces)) |
                                 auxiliary | NSWindowCollectionBehaviorMoveToActiveSpace;
}

static BOOL is_title_bar(NSWindow *window, NSEvent *event)
{
    const NSPoint point = event.locationInWindow;
    if (!NSMouseInRect(point, [window convertRectFromScreen:window.frame], NO) ||
        point.y < NSMaxY(window.contentLayoutRect))
        return NO;

    const NSWindowButton buttons[] = {
        NSWindowCloseButton, NSWindowMiniaturizeButton, NSWindowZoomButton
    };
    for (unsigned i = 0; i < sizeof buttons / sizeof buttons[0]; ++i) {
        NSButton *button = [window standardWindowButton:buttons[i]];
        if (button && !button.hidden &&
            NSPointInRect([button convertPoint:point fromView:nil], button.bounds))
            return NO;
    }
    return YES;
}

void *plat_settings_drag_begin(SDL_Window *sdl_window)
{
    NSWindow *window = native_window(sdl_window);
    if (!window) return NULL;

    __block BOOL tracking = NO;
    __block NSPoint anchor, initial_origin;
    // AppKit's title-bar tracking can coalesce position updates. Move with
    // each drag event while the existing SDL dialog loop stays responsive.
    id monitor = [NSEvent addLocalMonitorForEventsMatchingMask:
        NSEventMaskLeftMouseDown | NSEventMaskLeftMouseDragged | NSEventMaskLeftMouseUp
        handler:^NSEvent *(NSEvent *event) {
        if (event.type == NSEventTypeLeftMouseDown) {
            tracking = NO;
            if (event.window != window || !window.isKeyWindow || !window.isMovable ||
                event.clickCount != 1 || (event.modifierFlags & NSEventModifierFlagCommand) ||
                !is_title_bar(window, event))
                return event;

            anchor = [window convertPointToScreen:event.locationInWindow];
            initial_origin = window.frame.origin;
            tracking = YES;
            return nil;
        }
        if (!tracking) return event;
        if (event.window != window || !window.isKeyWindow) {
            tracking = NO;
            return event;
        }
        if (event.type == NSEventTypeLeftMouseUp) {
            tracking = NO;
            return nil;
        }

        const NSPoint pointer = [window convertPointToScreen:event.locationInWindow];
        const NSPoint origin = NSMakePoint(initial_origin.x + pointer.x - anchor.x,
                                          initial_origin.y + pointer.y - anchor.y);
        if (!NSEqualPoints(origin, window.frame.origin))
            [window setFrameOrigin:origin];
        return nil;
    }];
    return (__bridge_retained void *)monitor;
}

void plat_settings_drag_end(void *handle)
{
    id monitor = (__bridge_transfer id)handle;
    if (monitor) [NSEvent removeMonitor:monitor];
}
