#import <Foundation/Foundation.h>
#import "npapi_headers/npruntime_mac.h"
#import "../Shared/IPCProtocol.h"

NS_ASSUME_NONNULL_BEGIN

@class MFPluginInstance;

@interface MFStreamManager : NSObject

- (instancetype)initWithInstance:(MFPluginInstance *)instance;

- (void)handleIncomingMessage:(MFIPCMessage *)msg;

- (NPError)handleNPNGetURL:(NSString *)url
                    target:(nullable NSString *)target
                notifyData:(nullable void *)notifyData
                wantNotify:(BOOL)wantNotify;

- (NPError)handleNPNPostURL:(NSString *)url
                     target:(nullable NSString *)target
                       data:(NSData *)data
                     isFile:(BOOL)isFile
                 notifyData:(nullable void *)notifyData
                 wantNotify:(BOOL)wantNotify;

- (void)cancelAllStreams;

@end

NS_ASSUME_NONNULL_END
