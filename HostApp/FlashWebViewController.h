#import <Cocoa/Cocoa.h>
#import <WebKit/WebKit.h>

NS_ASSUME_NONNULL_BEGIN

@interface MFFlashWebViewController : NSObject

@property (nonatomic, strong, readonly) NSView *containerView;
@property (nonatomic, strong, readonly) WKWebView *webView;
@property (nonatomic, copy, nullable) void (^onStatusUpdate)(NSString *statusText);
@property (nonatomic, copy, nullable) void (^onURLChanged)(NSString *urlString);

- (instancetype)initWithHelperPath:(NSString *)helperPath
                        pluginPath:(NSString *)pluginPath
                          shimPath:(NSString *)shimPath;

- (BOOL)startHelperWithError:(NSError **)error;
- (void)shutdown;

- (void)loadURLString:(NSString *)urlOrPath;
- (void)loadLocalSWFFile:(NSURL *)swfURL;
- (void)goBack;
- (void)goForward;
- (void)reload;
- (void)setFlashOverlayHidden:(BOOL)hidden;
- (BOOL)isFlashOverlayHidden;
- (void)toggleDevTools;

@end

NS_ASSUME_NONNULL_END
