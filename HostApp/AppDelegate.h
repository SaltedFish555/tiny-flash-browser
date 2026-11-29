#import <Cocoa/Cocoa.h>

NS_ASSUME_NONNULL_BEGIN

@interface MFAppDelegate : NSObject <NSApplicationDelegate>
@property (nonatomic, copy, nullable) NSString *initialURL;
- (void)onReload:(nullable id)sender;
- (void)onToggleDevTools:(nullable id)sender;
@end

NS_ASSUME_NONNULL_END
