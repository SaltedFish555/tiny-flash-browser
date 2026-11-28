#import <Foundation/Foundation.h>
#import "npapi_headers/npruntime_mac.h"
#import "../Shared/IPCTransport.h"

NS_ASSUME_NONNULL_BEGIN

@class MFPluginInstance;

@interface MFPluginLoader : NSObject

@property (nonatomic, readonly) NPPluginFuncs pluginFuncs;
@property (nonatomic, readonly) NPNetscapeFuncs browserFuncs;
@property (nonatomic, strong, nullable) MFIPCTransport *transport;
@property (nonatomic, readonly) BOOL loaded;

+ (instancetype)sharedLoader;

- (BOOL)loadPluginAtPath:(NSString *)pluginPath error:(NSError **)error;
- (void)shutdown;

- (nullable MFPluginInstance *)instanceForId:(NSString *)instanceId;
- (nullable MFPluginInstance *)createInstanceWithId:(NSString *)instanceId
                                         parameters:(NSDictionary<NSString *, NSString *> *)params
                                            pageURL:(NSString *)pageURL
                                        envSnapshot:(nullable NSDictionary *)envSnapshot
                                              width:(double)width
                                             height:(double)height
                                        scaleFactor:(double)scaleFactor;
- (void)destroyInstanceWithId:(NSString *)instanceId;
- (void)destroyAllInstances;

// Dispatches an incoming IPC frame (used both by normal loop and reentrant waits)
- (void)handleIncomingMessage:(MFIPCMessage *)msg;

@end

NS_ASSUME_NONNULL_END
