#import <Cocoa/Cocoa.h>
#import "AppDelegate.h"

int main(int argc, const char *argv[]) {
    @autoreleasepool {
        [NSApplication sharedApplication];
        [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];

        // Basic main menu so Cmd+Q, Cmd+C, Cmd+V, Cmd+R work cleanly
        NSMenu *mainMenu = [[NSMenu alloc] init];
        NSMenuItem *appItem = [[NSMenuItem alloc] init];
        NSMenu *appMenu = [[NSMenu alloc] initWithTitle:@"MacFlash"];
        [appMenu addItemWithTitle:@"Quit MacFlash" action:@selector(terminate:) keyEquivalent:@"q"];
        appItem.submenu = appMenu;
        [mainMenu addItem:appItem];

        NSMenuItem *editItem = [[NSMenuItem alloc] init];
        NSMenu *editMenu = [[NSMenu alloc] initWithTitle:@"Edit"];
        [editMenu addItemWithTitle:@"Cut" action:@selector(cut:) keyEquivalent:@"x"];
        [editMenu addItemWithTitle:@"Copy" action:@selector(copy:) keyEquivalent:@"c"];
        [editMenu addItemWithTitle:@"Paste" action:@selector(paste:) keyEquivalent:@"v"];
        [editMenu addItemWithTitle:@"Select All" action:@selector(selectAll:) keyEquivalent:@"a"];
        editItem.submenu = editMenu;
        [mainMenu addItem:editItem];
        [NSApp setMainMenu:mainMenu];

        MFAppDelegate *delegate = [[MFAppDelegate alloc] init];
        if (argc > 1 && argv[1][0] != '-') {
            delegate.initialURL = [NSString stringWithUTF8String:argv[1]];
        }
        [NSApp setDelegate:delegate];
        [NSApp run];
    }
    return 0;
}
