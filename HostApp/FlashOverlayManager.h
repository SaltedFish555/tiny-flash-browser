#import <Cocoa/Cocoa.h>
#import <QuartzCore/QuartzCore.h>
#import "../Shared/IPCTransport.h"

NS_ASSUME_NONNULL_BEGIN

@interface MFFlashOverlayRootView : NSView
@end

@interface MFFlashOverlayManager : NSObject

@property (nonatomic, strong, readonly) MFFlashOverlayRootView *overlayView;
@property (nonatomic, readonly) NSUInteger activeCount;
@property (nonatomic, assign) BOOL manualHidden;

- (instancetype)initWithTransport:(MFIPCTransport *)transport;

- (void)attachOverlayToContainer:(NSView *)containerView;
- (void)setOverlayFrame:(NSRect)frame;
- (void)createOrUpdateViewForInstanceId:(NSString *)instanceId
                              contextId:(uint32_t)contextId
                             renderMode:(NSString *)renderMode
                               geometry:(NSDictionary *)geom;
- (void)updateGeometryForInstanceId:(NSString *)instanceId geometry:(NSDictionary *)geom;
- (void)updateBitmapFrameForInstanceId:(NSString *)instanceId
                                pixels:(NSData *)pixels
                            pixelWidth:(int)pw
                           pixelHeight:(int)ph
                           bytesPerRow:(size_t)bpr;
- (void)removeViewForInstanceId:(NSString *)instanceId;
- (void)removeAllViews;

@end

NS_ASSUME_NONNULL_END
