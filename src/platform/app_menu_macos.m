#import <AppKit/AppKit.h>

void plat_request_about_macos(void);
void plat_request_preferences_macos(void);

@interface Blink603AppMenu : NSObject
- (void)showAbout:(id)sender;
- (void)showPreferences:(id)sender;
@end

@implementation Blink603AppMenu
- (void)showAbout:(id)sender
{
    plat_request_about_macos();
}

- (void)showPreferences:(id)sender
{
    plat_request_preferences_macos();
}
@end

void plat_install_app_menu_macos(void)
{
    NSMenu *app_menu = NSApp.mainMenu.itemArray.firstObject.submenu;
    if (!app_menu) return;

    static Blink603AppMenu *target;
    if (!target) target = [[Blink603AppMenu alloc] init];
    NSInteger about_index = [app_menu indexOfItemWithTarget:nil andAction:@selector(orderFrontStandardAboutPanel:)];
    if (about_index >= 0) {
        NSMenuItem *about = [app_menu itemAtIndex:about_index];
        about.title = @"About Blink603";
        about.target = target;
        about.action = @selector(showAbout:);
    } else {
        about_index = [app_menu indexOfItemWithTarget:target andAction:@selector(showAbout:)];
    }

    if ([app_menu indexOfItemWithTarget:target andAction:@selector(showPreferences:)] >= 0) return;
    NSMenuItem *preferences = nil;
    for (NSMenuItem *item in app_menu.itemArray) {
        if (!item.action && [item.keyEquivalent isEqualToString:@","]) {
            preferences = item;
            break;
        }
    }
    if (!preferences) {
        NSInteger index = about_index + 1;
        if (index < app_menu.numberOfItems && [app_menu itemAtIndex:index].isSeparatorItem) ++index;
        else if (index > 0) [app_menu insertItem:NSMenuItem.separatorItem atIndex:index++];
        preferences = [[NSMenuItem alloc] initWithTitle:@"Preferences…" action:NULL keyEquivalent:@""];
        [app_menu insertItem:preferences atIndex:index];
        if (index + 1 < app_menu.numberOfItems && ![app_menu itemAtIndex:index + 1].isSeparatorItem)
            [app_menu insertItem:NSMenuItem.separatorItem atIndex:index + 1];
    }
    preferences.target = target;
    preferences.action = @selector(showPreferences:);
    preferences.keyEquivalent = @",";
    preferences.keyEquivalentModifierMask = NSEventModifierFlagCommand;
}
