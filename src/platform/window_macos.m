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
