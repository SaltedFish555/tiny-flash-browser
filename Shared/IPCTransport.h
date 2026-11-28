#import <Foundation/Foundation.h>
#import "IPCProtocol.h"

NS_ASSUME_NONNULL_BEGIN

typedef void (^MFIPCMessageHandler)(MFIPCMessage *message);
typedef void (^MFIPCDisconnectHandler)(void);

@interface MFIPCTransport : NSObject

@property (nonatomic, copy, nullable) MFIPCMessageHandler onMessage;
@property (nonatomic, copy, nullable) MFIPCDisconnectHandler onConnect;
@property (nonatomic, copy, nullable) MFIPCDisconnectHandler onDisconnect;
@property (nonatomic, readonly) BOOL isConnected;

// Server side (HostApp): listen on Unix Domain Socket path and accept a client.
- (BOOL)listenAtPath:(NSString *)socketPath error:(NSError **)error;

// Client side (Helper): connect to existing Unix Domain Socket path.
- (BOOL)connectToPath:(NSString *)socketPath error:(NSError **)error;

// Allocate a unique requestId (thread-safe).
- (uint32_t)nextRequestId;

// Asynchronous fire-and-forget send.
- (BOOL)sendType:(MFIPCMessageType)type
       requestId:(uint32_t)requestId
            json:(nullable NSDictionary *)json
          binary:(nullable NSData *)binary;

// Reentrant synchronous request/response wait.
// While waiting for a reply matching `replyType` and the allocated `requestId`,
// any other incoming messages can be dispatched via `reentrantHandler` on the calling thread
// (preventing deadlocks during nested JS <-> Flash calls).
- (nullable MFIPCMessage *)sendSyncType:(MFIPCMessageType)type
                                   json:(nullable NSDictionary *)json
                                 binary:(nullable NSData *)binary
                              replyType:(MFIPCMessageType)replyType
                                timeout:(NSTimeInterval)timeoutSeconds
                       reentrantHandler:(nullable MFIPCMessageHandler)reentrantHandler;

// Wait for a reply to an already-sent requestId (used by Host trampoline loop).
- (nullable MFIPCMessage *)waitForReplyToRequestId:(uint32_t)requestId
                                    matchingTypes:(NSArray<NSNumber *> *)replyTypes
                                          timeout:(NSTimeInterval)timeoutSeconds
                                 reentrantHandler:(nullable MFIPCMessageHandler)reentrantHandler;

- (void)close;

@end

NS_ASSUME_NONNULL_END
