#import <Cocoa/Cocoa.h>
#import "npapi_headers/npruntime_mac.h"
#import "../Shared/IPCProtocol.h"

NS_ASSUME_NONNULL_BEGIN

@class MFPluginInstance;

@interface MFInputEventBridge : NSObject

+ (void)dispatchMessage:(MFIPCMessage *)msg toInstance:(MFPluginInstance *)instance;
+ (NPError)handlePopUpContextMenu:(NPNSMenu *)menu forInstance:(MFPluginInstance *)instance;

@end

NS_ASSUME_NONNULL_END
