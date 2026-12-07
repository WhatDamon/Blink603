#import <AppKit/AppKit.h>
#include <SDL3/SDL_video.h>

#include "app_menu_macos.h"
#include "host_ui.h"

static NSString *const managerNotification = @"org.blink603.Blink603.ShowInstanceManager";

static SEL editor_action(NSInteger command)
{
    switch (command) {
    case UI_MENU_CUT: return @selector(cut:);
    case UI_MENU_COPY: return @selector(copy:);
    case UI_MENU_PASTE: return @selector(paste:);
    case UI_MENU_SELECT_ALL: return @selector(selectAll:);
    default: return NULL;
    }
}

int plat_menu_owns_key_window_macos(SDL_Window *window)
{
    if (!window) return 0;
    NSWindow *native = (__bridge NSWindow *)SDL_GetPointerProperty(SDL_GetWindowProperties(window),
        SDL_PROP_WINDOW_COCOA_WINDOW_POINTER, NULL);
    return native && native == NSApp.keyWindow && !native.attachedSheet;
}

@interface Blink603AppMenu : NSObject <NSMenuItemValidation>
@end

@implementation Blink603AppMenu
- (void)performCommand:(NSMenuItem *)item
{
    SEL action = editor_action(item.tag);
    NSResponder *responder = NSApp.keyWindow.firstResponder;
    if (action && [responder isKindOfClass:NSTextView.class]) {
        [NSApp sendAction:action to:responder from:item];
        return;
    }
    plat_request_menu_macos((int)item.tag);
}

- (BOOL)validateMenuItem:(NSMenuItem *)item
{
    if (item.action == @selector(openHelp:)) return YES;
    SEL action = editor_action(item.tag);
    NSResponder *responder = NSApp.keyWindow.firstResponder;
    if (action && [responder isKindOfClass:NSTextView.class]) {
        NSMenuItem *editorItem = [item copy];
        editorItem.action = action;
        return [(NSTextView *)responder validateMenuItem:editorItem];
    }
    int checked = 0;
    const char *title = NULL;
    const int enabled = plat_validate_menu_macos((int)item.tag, &checked, &title);
    item.state = checked ? NSControlStateValueOn : NSControlStateValueOff;
    if (title) item.title = @(title);
    return enabled != 0;
}

- (void)openHelp:(NSMenuItem *)item
{
    NSURL *url = [NSURL URLWithString:item.representedObject];
    if (url) [NSWorkspace.sharedWorkspace openURL:url];
}

- (void)showManager:(NSNotification *)notification
{
    (void)notification;
    plat_request_menu_macos(UI_MENU_MANAGER);
}
@end

static NSMenuItem *add_item(NSMenu *menu, NSString *title, SEL action, NSString *key, id target)
{
    NSMenuItem *item = [menu addItemWithTitle:title action:action keyEquivalent:key];
    item.target = target;
    return item;
}

static NSMenu *add_menu(NSMenu *parent, NSString *title)
{
    NSMenu *menu = [[NSMenu alloc] initWithTitle:title];
    add_item(parent, title, NULL, @"", nil).submenu = menu;
    return menu;
}

static NSMenu *top_menu(NSMenu *bar, NSString *title)
{
    for (NSMenuItem *item in bar.itemArray)
        if ([item.submenu.title isEqualToString:title]) return item.submenu;
    return add_menu(bar, title);
}

static void add_command(NSMenu *menu, Blink603AppMenu *target, NSString *title, int command, NSString *key)
{
    add_item(menu, title, @selector(performCommand:), key, target).tag = command;
}

static void add_guest_command(NSMenu *menu, Blink603AppMenu *target, NSString *title, host_ui_action action)
{
    add_command(menu, target, title, UI_MENU_GUEST_ACTION + action, @"");
}

void plat_install_app_menu_macos(void)
{
    NSMenu *bar = NSApp.mainMenu;
    if (!bar) return;

    static Blink603AppMenu *target;
    static __weak NSMenu *installed;
    if (bar == installed) return;
    installed = bar;
    if (!target) {
        target = [Blink603AppMenu new];
        [NSDistributedNotificationCenter.defaultCenter addObserver:target selector:@selector(showManager:)
            name:managerNotification object:@(NSProcessInfo.processInfo.processIdentifier).stringValue
            suspensionBehavior:NSNotificationSuspensionBehaviorDeliverImmediately];
    }

    NSMenu *app = bar.itemArray.firstObject.submenu;
    NSInteger aboutIndex = [app indexOfItemWithTarget:nil andAction:@selector(orderFrontStandardAboutPanel:)];
    NSMenuItem *about = aboutIndex >= 0 ? [app itemAtIndex:aboutIndex] :
        [[NSMenuItem alloc] initWithTitle:@"About Blink603" action:NULL keyEquivalent:@""];
    if (aboutIndex < 0) [app insertItem:about atIndex:0];
    about.title = @"About Blink603";
    about.target = target;
    about.action = @selector(performCommand:);
    about.tag = UI_MENU_ABOUT;

    NSMenuItem *preferences = nil;
    for (NSMenuItem *item in app.itemArray) {
        if ([item.keyEquivalent isEqualToString:@","]) { preferences = item; break; }
    }
    if (!preferences) {
        NSInteger index = [app indexOfItem:about] + 1;
        if (index < app.numberOfItems && [app itemAtIndex:index].isSeparatorItem) ++index;
        preferences = [[NSMenuItem alloc] initWithTitle:@"Preferences…" action:NULL keyEquivalent:@","];
        [app insertItem:preferences atIndex:index];
        [app insertItem:NSMenuItem.separatorItem atIndex:index + 1];
    }
    preferences.title = @"Preferences…";
    preferences.target = target;
    preferences.action = @selector(performCommand:);
    preferences.tag = UI_MENU_PREFERENCES;

    NSMenu *file = top_menu(bar, @"File");
    [file removeAllItems];
    add_command(file, target, @"New Instance…", UI_MENU_MANAGER_ACTION + HOST_MANAGER_NEW, @"n");
    add_command(file, target, @"Import System Disk…", UI_MENU_MANAGER_ACTION + HOST_MANAGER_IMPORT, @"");
    [file addItem:NSMenuItem.separatorItem];
    add_command(file, target, @"Reveal Instance Folder", UI_MENU_INSTANCE_FOLDER, @"");
    add_command(file, target, @"Open Run Log", UI_MENU_RUN_LOG, @"");
    [file addItem:NSMenuItem.separatorItem];
    add_command(file, target, @"Close Window", UI_MENU_CLOSE, @"w");

    NSMenu *edit = top_menu(bar, @"Edit");
    [edit removeAllItems];
    add_command(edit, target, @"Cut", UI_MENU_CUT, @"x");
    add_command(edit, target, @"Copy", UI_MENU_COPY, @"c");
    add_command(edit, target, @"Paste", UI_MENU_PASTE, @"v");
    add_command(edit, target, @"Select All", UI_MENU_SELECT_ALL, @"a");
    [edit addItem:NSMenuItem.separatorItem];
    add_command(edit, target, @"Find Instance", UI_MENU_MANAGER_ACTION + HOST_MANAGER_SEARCH, @"f");

    NSMenu *view = top_menu(bar, @"View");
    [view removeAllItems];
    NSMenu *scaling = add_menu(view, @"Scaling");
    add_guest_command(scaling, target, @"Fit to Window", HOST_UI_SCALE_FIT);
    add_guest_command(scaling, target, @"Integer Scale", HOST_UI_SCALE_INTEGER);
    add_guest_command(scaling, target, @"Original Pixels (1x)", HOST_UI_SCALE_ORIGINAL);
    add_command(view, target, @"Enter Full Screen", UI_MENU_GUEST_ACTION + HOST_UI_FULLSCREEN, @"f");
    view.itemArray.lastObject.keyEquivalentModifierMask = NSEventModifierFlagCommand | NSEventModifierFlagControl;
    [view addItem:NSMenuItem.separatorItem];
    add_guest_command(view, target, @"Take Screenshot", HOST_UI_SCREENSHOT);
    add_guest_command(view, target, @"Copy Screenshot", HOST_UI_COPY_SCREENSHOT);

    NSMenu *machine = top_menu(bar, @"Machine");
    [machine removeAllItems];
    add_command(machine, target, @"Start Instance", UI_MENU_MANAGER_ACTION + HOST_MANAGER_START, @"");
    add_guest_command(machine, target, @"Pause", HOST_UI_PAUSE);
    add_guest_command(machine, target, @"Suspend", HOST_UI_SUSPEND);
    add_guest_command(machine, target, @"Restart…", HOST_UI_RESET);
    add_guest_command(machine, target, @"Shut Down BeOS…", HOST_UI_GUEST_SHUTDOWN);
    add_guest_command(machine, target, @"Power Off…", HOST_UI_POWER);
    [machine addItem:NSMenuItem.separatorItem];
    add_command(machine, target, @"Instance Settings…", UI_MENU_MANAGER_ACTION + HOST_MANAGER_SETTINGS, @"e");
    add_guest_command(machine, target, @"Runtime Settings…", HOST_UI_SETTINGS);
    NSMenu *media = add_menu(machine, @"Media");
    add_guest_command(media, target, @"CD Drive…", HOST_UI_CD);
    add_guest_command(media, target, @"Floppy Drive…", HOST_UI_FLOPPY);
    NSMenu *input = add_menu(machine, @"Input");
    add_command(input, target, @"Release Mouse", UI_MENU_RELEASE_MOUSE, [NSString stringWithFormat:@"%C", (unichar)NSF12FunctionKey]);
    input.itemArray.lastObject.keyEquivalentModifierMask = NSEventModifierFlagControl;
    add_guest_command(input, target, @"Send Ctrl+Alt+Delete", HOST_UI_CTRL_ALT_DELETE);
    NSMenu *tools = add_menu(machine, @"Guest Tools");
    add_guest_command(tools, target, @"Install Guest Tools…", HOST_UI_INSTALL_GUEST_TOOLS);
    add_guest_command(tools, target, @"Guest Daemon Status…", HOST_UI_GUEST_DAEMON_STATUS);
    add_guest_command(tools, target, @"Clipboard Sync", HOST_UI_GUEST_CLIPBOARD);
    add_guest_command(tools, target, @"Send Text to BeOS…", HOST_UI_SEND_GUEST_TEXT);

    NSMenu *window = top_menu(bar, @"Window");
    [window removeAllItems];
    add_command(window, target, @"Show Instance Manager", UI_MENU_MANAGER, @"");
    [window addItem:NSMenuItem.separatorItem];
    add_item(window, @"Minimize", @selector(performMiniaturize:), @"m", nil);
    add_item(window, @"Zoom", @selector(performZoom:), @"", nil);
    [window addItem:NSMenuItem.separatorItem];
    add_item(window, @"Bring All to Front", @selector(arrangeInFront:), @"", nil);
    NSApp.windowsMenu = window;

    NSMenu *help = top_menu(bar, @"Help");
    [help removeAllItems];
    const char *const names[] = {"Blink603 Guide", "Guest Compatibility", "Guest Tools Guide", "GitHub Repository"};
    const char *const paths[] = {"/blob/main/README.md", "/blob/main/docs/COMPATIBILITY.md",
                                "/blob/main/docs/GUEST-TOOLS.md", ""};
    for (unsigned i = 0; i < sizeof paths / sizeof *paths; ++i) {
        if (i == 3) [help addItem:NSMenuItem.separatorItem];
        NSMenuItem *item = add_item(help, @(names[i]), @selector(openHelp:), @"", target);
        item.representedObject = [@"https://github.com/WhatDamon/Blink603" stringByAppendingString:@(paths[i])];
    }
    NSApp.helpMenu = help;

    // SDL supplies the Application menu and may place Window ahead of our menus.
    NSMenu *const ordered[] = {file, edit, view, machine, window, help};
    for (unsigned i = 0; i < sizeof ordered / sizeof *ordered; ++i) {
        NSMenuItem *item = [bar itemAtIndex:[bar indexOfItemWithSubmenu:ordered[i]]];
        [bar removeItem:item];
        [bar insertItem:item atIndex:i + 1];
    }
}

int plat_show_instance_manager_macos(int parent_pid)
{
    NSRunningApplication *parent = parent_pid > 1
        ? [NSRunningApplication runningApplicationWithProcessIdentifier:parent_pid] : nil;
    NSURL *executable = NSBundle.mainBundle.executableURL;
    if (!executable) return 0;
    if (parent && !parent.terminated && [parent.executableURL isEqual:executable]) {
        if (@available(macOS 14, *)) [NSApp yieldActivationToApplication:parent];
        [NSDistributedNotificationCenter.defaultCenter postNotificationName:managerNotification
            object:@(parent_pid).stringValue userInfo:nil deliverImmediately:YES];
        [parent activateWithOptions:NSApplicationActivateAllWindows];
        return 1;
    }
    NSTask *task = [NSTask new];
    task.executableURL = executable;
    task.arguments = @[@"-manager"];
    return [task launchAndReturnError:NULL];
}
