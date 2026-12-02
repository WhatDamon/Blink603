#import <AppKit/AppKit.h>

void plat_request_about_macos(void);

@interface Blink603AboutMenu : NSObject
- (void)showAbout:(id)sender;
@end

@implementation Blink603AboutMenu
- (void)showAbout:(id)sender
{
    plat_request_about_macos();
}
@end

void plat_install_about_menu_macos(void)
{
    NSMenu *app_menu = NSApp.mainMenu.itemArray.firstObject.submenu;
    const NSInteger index = [app_menu indexOfItemWithTarget:nil andAction:@selector(orderFrontStandardAboutPanel:)];
    if (!app_menu || index < 0) return;

    static Blink603AboutMenu *target;
    if (!target) target = [[Blink603AboutMenu alloc] init];
    NSMenuItem *about = [app_menu itemAtIndex:index];
    about.title = @"About Blink603";
    about.target = target;
    about.action = @selector(showAbout:);
}
