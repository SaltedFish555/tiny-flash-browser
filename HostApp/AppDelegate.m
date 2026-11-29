#import "AppDelegate.h"
#import "FlashWebViewController.h"

@interface MFAppDelegate () <NSTextFieldDelegate> {
    NSWindow *_window;
    NSTextField *_urlField;
    NSTextField *_statusLabel;
    MFFlashWebViewController *_webController;
}
@end

@implementation MFAppDelegate

- (NSString *)resolveResourcePath:(NSString *)relInBundle fallbackRelative:(NSString *)fallbackRel {
    NSString *bundlePath = [NSBundle mainBundle].bundlePath;
    NSString *candidate = [bundlePath stringByAppendingPathComponent:relInBundle];
    if ([[NSFileManager defaultManager] fileExistsAtPath:candidate]) {
        return candidate;
    }
    NSString *cwd = [[NSFileManager defaultManager] currentDirectoryPath];
    return [cwd stringByAppendingPathComponent:fallbackRel];
}

- (void)applicationDidFinishLaunching:(NSNotification *)notification {
    NSRect frame = NSMakeRect(120, 100, 1080, 780);
    NSWindowStyleMask style = NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                              NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable;
    _window = [[NSWindow alloc] initWithContentRect:frame styleMask:style backing:NSBackingStoreBuffered defer:NO];
    _window.title = @"MacFlash Browser (arm64 WKWebView + x86_64 NPAPI CALayerHost)";
    _window.minSize = NSMakeSize(640, 480);

    NSView *root = _window.contentView;
    const CGFloat toolbarH = 40.0;
    const CGFloat statusH = 24.0;
    NSRect bounds = root.bounds;

    // Top navigation bar
    NSView *toolbar = [[NSView alloc] initWithFrame:NSMakeRect(0, bounds.size.height - toolbarH, bounds.size.width, toolbarH)];
    toolbar.autoresizingMask = NSViewWidthSizable | NSViewMinYMargin;

    NSButton *backBtn = [NSButton buttonWithTitle:@"◀" target:self action:@selector(onBack:)];
    backBtn.frame = NSMakeRect(8, 7, 32, 26);
    NSButton *fwdBtn = [NSButton buttonWithTitle:@"▶" target:self action:@selector(onForward:)];
    fwdBtn.frame = NSMakeRect(42, 7, 32, 26);
    NSButton *reloadBtn = [NSButton buttonWithTitle:@"↻" target:self action:@selector(onReload:)];
    reloadBtn.frame = NSMakeRect(76, 7, 32, 26);

    NSButton *devToolsBtn = [NSButton buttonWithTitle:@"DevTools" target:self action:@selector(onToggleDevTools:)];
    devToolsBtn.frame = NSMakeRect(bounds.size.width - 304, 7, 78, 26);
    devToolsBtn.autoresizingMask = NSViewMinXMargin;

    NSButton *toggleFlashBtn = [NSButton buttonWithTitle:@"Hide Flash" target:self action:@selector(onToggleFlash:)];
    toggleFlashBtn.frame = NSMakeRect(bounds.size.width - 222, 7, 92, 26);
    toggleFlashBtn.autoresizingMask = NSViewMinXMargin;

    NSButton *openBtn = [NSButton buttonWithTitle:@"Open SWF/HTML" target:self action:@selector(onOpenFile:)];
    openBtn.frame = NSMakeRect(bounds.size.width - 126, 7, 118, 26);
    openBtn.autoresizingMask = NSViewMinXMargin;

    _urlField = [[NSTextField alloc] initWithFrame:NSMakeRect(114, 8, bounds.size.width - 424, 24)];
    _urlField.autoresizingMask = NSViewWidthSizable;
    _urlField.placeholderString = @"Enter URL or local .html / .swf path...";
    _urlField.target = self;
    _urlField.action = @selector(onURLSubmit:);

    [toolbar addSubview:backBtn];
    [toolbar addSubview:fwdBtn];
    [toolbar addSubview:reloadBtn];
    [toolbar addSubview:_urlField];
    [toolbar addSubview:devToolsBtn];
    [toolbar addSubview:toggleFlashBtn];
    [toolbar addSubview:openBtn];
    [root addSubview:toolbar];

    // Bottom status bar
    _statusLabel = [[NSTextField alloc] initWithFrame:NSMakeRect(10, 3, bounds.size.width - 20, statusH - 6)];
    _statusLabel.autoresizingMask = NSViewWidthSizable | NSViewMaxYMargin;
    _statusLabel.editable = NO;
    _statusLabel.bordered = NO;
    _statusLabel.drawsBackground = NO;
    _statusLabel.font = [NSFont monospacedSystemFontOfSize:11 weight:NSFontWeightRegular];
    _statusLabel.textColor = [NSColor secondaryLabelColor];
    _statusLabel.stringValue = @"Starting x86_64 Flash helper...";
    [root addSubview:_statusLabel];

    // Main web + Flash overlay container
    NSString *helperPath = [self resolveResourcePath:@"Contents/Helpers/MacFlashPluginHost"
                                    fallbackRelative:@"build/MacFlashBrowser.app/Contents/Helpers/MacFlashPluginHost"];
    NSString *pluginPath = [self resolveResourcePath:@"Contents/PlugIns/Flash Player.plugin"
                                    fallbackRelative:@"Flash Player.plugin"];
    NSString *shimPath   = [self resolveResourcePath:@"Contents/Resources/flash_shim.js"
                                    fallbackRelative:@"HostApp/Resources/flash_shim.js"];

    _webController = [[MFFlashWebViewController alloc] initWithHelperPath:helperPath
                                                               pluginPath:pluginPath
                                                                 shimPath:shimPath];
    _webController.containerView.frame = NSMakeRect(0, statusH, bounds.size.width, bounds.size.height - toolbarH - statusH);
    [root addSubview:_webController.containerView];

    __weak typeof(self) weakSelf = self;
    _webController.onStatusUpdate = ^(NSString *statusText) {
        __strong typeof(weakSelf) s = weakSelf;
        if (s) s->_statusLabel.stringValue = statusText;
    };
    _webController.onURLChanged = ^(NSString *urlString) {
        __strong typeof(weakSelf) s = weakSelf;
        if (s) s->_urlField.stringValue = urlString;
    };

    NSError *err = nil;
    if (![_webController startHelperWithError:&err]) {
        _statusLabel.stringValue = [NSString stringWithFormat:@"Helper Error: %@", err.localizedDescription];
    }

    [_window makeKeyAndOrderFront:nil];
    [NSApp activateIgnoringOtherApps:YES];

    NSString *target = self.initialURL;
    if (target.length == 0) {
        NSString *defaultPage = [self resolveResourcePath:@"Contents/Resources/test_page.html"
                                         fallbackRelative:@"Tests/test_page.html"];
        if ([[NSFileManager defaultManager] fileExistsAtPath:defaultPage]) {
            target = defaultPage;
        }
    }
    if (target.length > 0) {
        _urlField.stringValue = target;
        [_webController loadURLString:target];
    }
}

- (void)onBack:(id)sender           { [_webController goBack]; }
- (void)onForward:(id)sender        { [_webController goForward]; }
- (void)onReload:(id)sender         { [_webController reload]; }
- (void)onToggleDevTools:(id)sender { [_webController toggleDevTools]; }

- (void)onURLSubmit:(id)sender {
    [_webController loadURLString:_urlField.stringValue];
}

- (void)onToggleFlash:(NSButton *)sender {
    BOOL nextHidden = ![_webController isFlashOverlayHidden];
    [_webController setFlashOverlayHidden:nextHidden];
    sender.title = nextHidden ? @"Show Flash" : @"Hide Flash";
}

- (void)onOpenFile:(id)sender {
    NSOpenPanel *panel = [NSOpenPanel openPanel];
    panel.canChooseFiles = YES;
    panel.canChooseDirectories = NO;
    panel.allowsMultipleSelection = NO;
    [panel beginSheetModalForWindow:_window completionHandler:^(NSModalResponse result) {
        if (result == NSModalResponseOK && panel.URL) {
            [self->_webController loadURLString:panel.URL.path];
        }
    }];
}

- (void)applicationWillTerminate:(NSNotification *)notification {
    [_webController shutdown];
}

- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication *)sender {
    return YES;
}

@end
