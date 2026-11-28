#import <Foundation/Foundation.h>
#import "npapi_headers/npruntime_mac.h"
#import "../Shared/IPCProtocol.h"

NS_ASSUME_NONNULL_BEGIN

@class MFPluginInstance;

@interface MFNPRuntimeBridge : NSObject

+ (void)populateNetscapeFuncs:(NPNetscapeFuncs *)funcs;

- (instancetype)initWithInstance:(MFPluginInstance *)instance;

- (NPObject *)retainWindowObject;
- (NPObject *)retainPluginElementObject;

- (BOOL)evaluateJavaScriptString:(NSString *)script result:(nullable NPVariant *)outResult;
- (void)handleFlashInvokeMessage:(MFIPCMessage *)msg;
- (void)handleFlashHasMemberMessage:(MFIPCMessage *)msg;
- (void)invalidate;

@end

NS_ASSUME_NONNULL_END
