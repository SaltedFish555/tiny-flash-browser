#import <Cocoa/Cocoa.h>
#import <QuartzCore/QuartzCore.h>
#import "npapi_headers/npruntime_mac.h"
#import "../Shared/IPCTransport.h"

NS_ASSUME_NONNULL_BEGIN

@class MFPluginLoader;
@class MFStreamManager;
@class MFNPRuntimeBridge;

@interface MFPluginInstance : NSObject

@property (nonatomic, copy, readonly) NSString *instanceId;
@property (nonatomic, weak, readonly) MFPluginLoader *loader;
@property (nonatomic, weak, readonly) MFIPCTransport *transport;
@property (nonatomic, readonly) NPP npp;
@property (nonatomic, readonly) uint32_t contextId;
@property (nonatomic, copy, readonly) NSString *renderMode;
@property (nonatomic, readonly) BOOL useBitmapFallback;
@property (nonatomic, copy) NSString *pageURL;
@property (nonatomic, copy) NSString *userAgent;
@property (nonatomic, strong) NSDictionary *envSnapshot;

@property (nonatomic, assign) NPDrawingModel drawingModel;
@property (nonatomic, assign) NPEventModel eventModel;
@property (nonatomic, assign) BOOL transparent;
@property (nonatomic, assign) BOOL visible;
@property (nonatomic, assign) BOOL destroyed;
@property (nonatomic, assign) double width;
@property (nonatomic, assign) double height;
@property (nonatomic, assign) double scaleFactor;
@property (nonatomic, assign) double windowOriginX;
@property (nonatomic, assign) double windowOriginY;
@property (nonatomic, assign) double screenOriginX;
@property (nonatomic, assign) double screenOriginY;
@property (nonatomic, assign) uint64_t invalidateCount;

@property (nonatomic, strong, readonly) MFStreamManager *streamManager;
@property (nonatomic, strong, readonly) MFNPRuntimeBridge *runtimeBridge;

- (instancetype)initWithInstanceId:(NSString *)instanceId
                            loader:(MFPluginLoader *)loader
                         transport:(MFIPCTransport *)transport;

- (BOOL)startWithParameters:(NSDictionary<NSString *, NSString *> *)params
                    pageURL:(NSString *)pageURL
                envSnapshot:(nullable NSDictionary *)envSnapshot
                      width:(double)width
                     height:(double)height
                scaleFactor:(double)scaleFactor;

- (void)updateGeometryWithJSON:(NSDictionary *)json;
- (void)updateEnvSnapshot:(NSDictionary *)env;
- (void)destroy;

// NPAPI callbacks routed from PluginLoader
- (void)handleInvalidateRect:(nullable NPRect *)invalidRect;
- (uint32_t)scheduleTimerWithIntervalMs:(uint32_t)intervalMs repeat:(BOOL)repeat callback:(void (*)(NPP, uint32_t))callback;
- (void)unscheduleTimerWithId:(uint32_t)timerId;
- (void)scheduleAsyncCall:(void (*)(void *))func userData:(void *)userData;
- (NPBool)convertPointX:(double)sourceX y:(double)sourceY fromSpace:(NPCoordinateSpace)sourceSpace
                  destX:(double *)destX destY:(double *)destY toSpace:(NPCoordinateSpace)destSpace;

@end

NS_ASSUME_NONNULL_END
