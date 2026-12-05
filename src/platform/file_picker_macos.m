#import <AppKit/AppKit.h>
#include <SDL3/SDL_video.h>

#include "platform/native_file_picker.h"
#include "disk/disk.h"

@interface BlinkFileFilter : NSObject <NSOpenSavePanelDelegate>
@property enum file_picker_kind kind;
@end

@implementation BlinkFileFilter
- (BOOL)panel:(id)panel shouldEnableURL:(NSURL *)url
{
    (void)panel;
    NSNumber *directory = nil;
    if ([url getResourceValue:&directory forKey:NSURLIsDirectoryKey error:NULL] && directory.boolValue)
        return YES;
    const char *path = url.fileSystemRepresentation;
    if (!path) return NO;
    return self.kind == FILE_PICK_CD ? bebox_path_is_cd(path) : !bebox_path_is_cd(path);
}
@end

int plat_native_file_pick(const struct native_file_request *request)
{
    @autoreleasepool {
        const SDL_PropertiesID properties = SDL_GetWindowProperties(request->owner);
        if (!properties) return NATIVE_PICK_UNAVAILABLE;
        NSWindow *parent = (__bridge NSWindow *)SDL_GetPointerProperty(
            properties, SDL_PROP_WINDOW_COCOA_WINDOW_POINTER, NULL);
        if (!parent || !parent.isVisible || parent.attachedSheet) return NATIVE_PICK_UNAVAILABLE;

        NSOpenPanel *panel = [NSOpenPanel openPanel];
        if (!panel) return NATIVE_PICK_UNAVAILABLE;
        const BOOL folder = file_picker_chooses_folder(request->kind);
        panel.title = [NSString stringWithUTF8String:request->title];
        panel.canChooseFiles = !folder;
        panel.canChooseDirectories = folder;
        panel.allowsMultipleSelection = NO;
        panel.resolvesAliases = YES;
        panel.canCreateDirectories = request->kind == FILE_PICK_LIBRARY;
        if (folder) panel.prompt = @"Use Folder";
        if (request->directory) {
            panel.directoryURL = [NSURL fileURLWithFileSystemRepresentation:request->directory
                                                              isDirectory:YES relativeToURL:nil];
        }

        __attribute__((objc_precise_lifetime)) BlinkFileFilter *filter = nil;
        if (request->kind == FILE_PICK_CD || request->kind == FILE_PICK_DISK) {
            filter = [BlinkFileFilter new];
            filter.kind = request->kind;
            panel.delegate = filter;
        }

        __block BOOL finished = NO;
        __block NSModalResponse response = NSModalResponseCancel;
        [panel beginSheetModalForWindow:parent completionHandler:^(NSModalResponse code) {
            response = code;
            finished = YES;
        }];
        int interrupted = 0;
        while (!finished && !interrupted) {
            @autoreleasepool {
                interrupted = request->wait(request->context);
            }
        }
        if (interrupted && !finished) [panel cancel:nil];
        panel.delegate = nil;
        if (interrupted) return NATIVE_PICK_INTERRUPTED;
        if (response != NSModalResponseOK) return NATIVE_PICK_CANCELLED;
        return native_file_pick_copy(request, panel.URL.fileSystemRepresentation);
    }
}
