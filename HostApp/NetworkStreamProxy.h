#import <Foundation/Foundation.h>
#import <WebKit/WebKit.h>
#import "../Shared/IPCTransport.h"

NS_ASSUME_NONNULL_BEGIN

@interface MFNetworkStreamProxy : NSObject

- (instancetype)initWithTransport:(MFIPCTransport *)transport webView:(WKWebView *)webView;

- (void)fetchURL:(NSString *)urlString
   forInstanceId:(NSString *)instanceId
         baseURL:(nullable NSURL *)baseURL
          method:(NSString *)method
        postBody:(nullable NSData *)postBody
      wantNotify:(BOOL)wantNotify
        notifyId:(uint64_t)notifyId;

- (void)cancelStreamsForInstanceId:(NSString *)instanceId;
- (void)cancelAll;

@end

NS_ASSUME_NONNULL_END
