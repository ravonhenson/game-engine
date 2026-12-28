#include "platform/dialog.h"

#import <Cocoa/Cocoa.h>

namespace platform {
std::optional<std::string> project_directory() {
    @autoreleasepool {
        [NSApplication sharedApplication];
        [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
        [NSApp finishLaunching];
        [NSApp activateIgnoringOtherApps:YES];
        NSOpenPanel* panel = [NSOpenPanel openPanel];
        panel.canChooseDirectories = YES;
        panel.canChooseFiles = NO;
        panel.canCreateDirectories = YES;
        panel.allowsMultipleSelection = NO;
        panel.message = @"Open a project folder or choose an empty folder to create a game.";
        panel.prompt = @"Open or Create";
        if ([panel runModal] != NSModalResponseOK) return {};
        return std::string(panel.URL.fileSystemRepresentation);
    }
}

void project_error(const char* error) {
    @autoreleasepool {
        NSAlert* alert = [NSAlert new];
        alert.messageText = @"Could not open the project";
        alert.informativeText = [NSString stringWithUTF8String:error];
        [alert runModal];
    }
}
}  // namespace platform
