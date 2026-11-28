#import <Foundation/Foundation.h>
#import "../Shared/IPCTransport.h"

NS_ASSUME_NONNULL_BEGIN

@interface MFHelperProcessManager : NSObject

@property (nonatomic, strong, readonly, nullable) MFIPCTransport *transport;
@property (nonatomic, readonly) BOOL isRunning;
@property (nonatomic, copy, nullable) MFIPCMessageHandler onMessage;
@property (nonatomic, copy, nullable) void (^onStateChanged)(BOOL running, NSString *statusText);

- (BOOL)startWithHelperPath:(NSString *)helperPath
                 pluginPath:(NSString *)pluginPath
                      error:(NSError **)error;

- (void)stop;

@end

NS_ASSUME_NONNULL_END
