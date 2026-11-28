#import "FlashWebViewController.h"
#import "HelperProcessManager.h"
#import "FlashOverlayManager.h"
#import "NetworkStreamProxy.h"
#import "../Shared/IPCProtocol.h"

@interface MFInstanceMeta : NSObject
@property (nonatomic, copy) NSString *instanceId;
@property (nonatomic, copy) NSString *srcURL;
@property (nonatomic, copy) NSString *pageURL;
@property (nonatomic, strong, nullable) WKFrameInfo *frameInfo;
@property (nonatomic, strong) NSDictionary *params;
@property (nonatomic, strong) NSDictionary *env;
@property (nonatomic, strong) NSDictionary *geom;
@property (nonatomic, assign) BOOL sentToHelper;
@property (nonatomic, assign) uint32_t contextId;
@end
@implementation MFInstanceMeta
@end

@interface MFFlashWebViewController () <WKScriptMessageHandler, WKNavigationDelegate, WKUIDelegate> {
    NSString *_helperPath;
    NSString *_pluginPath;
    NSString *_shimPath;

    NSView *_containerView;
    WKWebView *_webView;
    MFHelperProcessManager *_helperManager;
    MFFlashOverlayManager *_overlayManager;
    MFNetworkStreamProxy *_streamProxy;
    NSMutableDictionary<NSString *, MFInstanceMeta *> *_instances;
    NSMutableArray<NSWindow *> *_popupWindows;
    NSString *_helperStatus;
}
@end

@implementation MFFlashWebViewController

- (instancetype)initWithHelperPath:(NSString *)helperPath
                        pluginPath:(NSString *)pluginPath
                          shimPath:(NSString *)shimPath {
    self = [super init];
    if (self) {
        _helperPath = [helperPath copy];
        _pluginPath = [pluginPath copy];
        _shimPath = [shimPath copy];
        _instances = [NSMutableDictionary dictionary];
        _popupWindows = [NSMutableArray array];
        _helperStatus = @"Initializing";

        [self setupViews];
    }
    return self;
}

- (void)setupViews {
    _containerView = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, 1024, 720)];
    _containerView.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;

    WKWebViewConfiguration *cfg = [[WKWebViewConfiguration alloc] init];
    WKUserContentController *ucc = [[WKUserContentController alloc] init];
    [ucc addScriptMessageHandler:self name:@"macflash"];

    NSString *shimJS = [NSString stringWithContentsOfFile:_shimPath encoding:NSUTF8StringEncoding error:nil];
    if (shimJS.length > 0) {
        WKUserScript *script = [[WKUserScript alloc] initWithSource:shimJS
                                                      injectionTime:WKUserScriptInjectionTimeAtDocumentStart
                                                   forMainFrameOnly:NO];
        [ucc addUserScript:script];
    }
    cfg.userContentController = ucc;
    [cfg.preferences setValue:@YES forKey:@"allowFileAccessFromFileURLs"];
    @try {
        [cfg setValue:@YES forKey:@"allowUniversalAccessFromFileURLs"];
    } @catch (NSException *ex) {}

    _webView = [[WKWebView alloc] initWithFrame:_containerView.bounds configuration:cfg];
    _webView.customUserAgent = @"Mozilla/5.0 (Macintosh; Intel Mac OS X 10_15_7) AppleWebKit/605.1.15 (KHTML, like Gecko) Version/13.1.2 Safari/605.1.15";
    _webView.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    _webView.navigationDelegate = self;
    _webView.UIDelegate = self;
    [_containerView addSubview:_webView];

    _helperManager = [[MFHelperProcessManager alloc] init];
    __weak typeof(self) weakSelf = self;
    _helperManager.onMessage = ^(MFIPCMessage *msg) {
        [weakSelf handleHelperMessage:msg];
    };
    _helperManager.onStateChanged = ^(BOOL running, NSString *statusText) {
        __strong typeof(weakSelf) s = weakSelf;
        if (!s) return;
        s->_helperStatus = statusText;
        if (running) {
            [s flushPendingInstancesToHelper];
        }
        [s publishStatus];
    };
}

- (BOOL)startHelperWithError:(NSError **)error {
    BOOL ok = [_helperManager startWithHelperPath:_helperPath pluginPath:_pluginPath error:error];
    if (!ok) return NO;

    _overlayManager = [[MFFlashOverlayManager alloc] initWithTransport:_helperManager.transport];
    [_overlayManager attachOverlayToContainer:_containerView];
    _streamProxy = [[MFNetworkStreamProxy alloc] initWithTransport:_helperManager.transport webView:_webView];
    [self publishStatus];
    return YES;
}

- (void)shutdown {
    [_streamProxy cancelAll];
    [_overlayManager removeAllViews];
    [_instances removeAllObjects];
    [_helperManager stop];
}

- (void)publishStatus {
    if (!self.onStatusUpdate) return;
    NSMutableArray<NSString *> *cids = [NSMutableArray array];
    for (MFInstanceMeta *m in _instances.allValues) {
        if (m.contextId > 0) [cids addObject:[NSString stringWithFormat:@"%u", m.contextId]];
    }
    NSString *ctxDesc = cids.count > 0 ? [NSString stringWithFormat:@" | contextId: %@", [cids componentsJoinedByString:@","]] : @"";
    NSString *text = [NSString stringWithFormat:@"%@ | Flash Instances: %lu%@",
                      _helperStatus, (unsigned long)_instances.count, ctxDesc];
    self.onStatusUpdate(text);
}

#pragma mark - Navigation Helpers

- (void)loadURLString:(NSString *)urlOrPath {
    NSString *trimmed = [urlOrPath stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceAndNewlineCharacterSet]];
    if (trimmed.length == 0) return;

    if ([trimmed hasPrefix:@"/"] || [[NSFileManager defaultManager] fileExistsAtPath:trimmed]) {
        NSURL *fileURL = [NSURL fileURLWithPath:trimmed];
        if ([fileURL.pathExtension.lowercaseString isEqualToString:@"swf"]) {
            [self loadLocalSWFFile:fileURL];
        } else {
            [_webView loadFileURL:fileURL allowingReadAccessToURL:[fileURL URLByDeletingLastPathComponent]];
        }
        return;
    }

    NSURL *u = [NSURL URLWithString:trimmed];
    if (!u || u.scheme.length == 0) {
        u = [NSURL URLWithString:[@"https://" stringByAppendingString:trimmed]];
    }
    if (!u) return;
    if (u.isFileURL) {
        if ([u.pathExtension.lowercaseString isEqualToString:@"swf"]) {
            [self loadLocalSWFFile:u];
        } else {
            [_webView loadFileURL:u allowingReadAccessToURL:[u URLByDeletingLastPathComponent]];
        }
    } else {
        [_webView loadRequest:[NSURLRequest requestWithURL:u]];
    }
}

- (void)loadLocalSWFFile:(NSURL *)swfURL {
    NSString *fileName = swfURL.lastPathComponent;
    NSString *html = [NSString stringWithFormat:
        @"<!doctype html><html><head><meta charset='utf-8'><title>%@</title>"
        @"<style>html,body{margin:0;padding:0;width:100%%;height:100%%;background:#1a1a1f;overflow:hidden;}"
        @"embed{width:100vw;height:100vh;display:block;}</style></head><body>"
        @"<embed id='standalone_swf' src='%@' type='application/x-shockwave-flash' "
        @"allowscriptaccess='always' wmode='direct' quality='high'></embed></body></html>",
        fileName, [fileName stringByAddingPercentEncodingWithAllowedCharacters:[NSCharacterSet URLPathAllowedCharacterSet]]];
    [_webView loadHTMLString:html baseURL:[swfURL URLByDeletingLastPathComponent]];
    if (self.onURLChanged) self.onURLChanged(swfURL.path);
}

- (void)goBack    { if (_webView.canGoBack) [_webView goBack]; }
- (void)goForward { if (_webView.canGoForward) [_webView goForward]; }
- (void)reload    { [_webView reload]; }
- (void)setFlashOverlayHidden:(BOOL)hidden { _overlayManager.manualHidden = hidden; }
- (BOOL)isFlashOverlayHidden { return _overlayManager.manualHidden; }

- (void)clearAllInstances {
    for (NSString *instId in [_instances.allKeys copy]) {
        [_streamProxy cancelStreamsForInstanceId:instId];
        [_overlayManager removeViewForInstanceId:instId];
        [_helperManager.transport sendType:MFMsgDestroyInstance requestId:0 json:@{@"instanceId": instId} binary:nil];
    }
    [_instances removeAllObjects];
    [self publishStatus];
}

#pragma mark - WKNavigationDelegate

- (void)webView:(WKWebView *)webView didCommitNavigation:(WKNavigation *)navigation {
    [self clearAllInstances];
    if (self.onURLChanged && webView.URL.absoluteString.length > 0) {
        self.onURLChanged(webView.URL.absoluteString);
    }
}

- (void)webView:(WKWebView *)webView didFinishNavigation:(WKNavigation *)navigation {
    if (self.onURLChanged && webView.URL.absoluteString.length > 0) {
        self.onURLChanged(webView.URL.absoluteString);
    }
}

- (void)sendCreateForMeta:(MFInstanceMeta *)meta {
    if (meta.sentToHelper || !_helperManager.transport.isConnected) return;
    meta.sentToHelper = YES;
    NSDictionary *geom = meta.geom ?: @{};
    double w = [geom[@"width"] doubleValue];
    double h = [geom[@"height"] doubleValue];
    double dpr = [geom[@"dpr"] doubleValue];
    if (dpr <= 0) dpr = _webView.window.backingScaleFactor ?: 2.0;

    [_helperManager.transport sendType:MFMsgCreateInstance
                             requestId:[_helperManager.transport nextRequestId]
                                  json:@{
                                      @"instanceId": meta.instanceId,
                                      @"params": meta.params ?: @{},
                                      @"pageURL": meta.pageURL ?: @"",
                                      @"env": meta.env ?: @{},
                                      @"width": @(MAX(1.0, w)),
                                      @"height": @(MAX(1.0, h)),
                                      @"scaleFactor": @(dpr)
                                  }
                                binary:nil];
}

- (void)flushPendingInstancesToHelper {
    for (MFInstanceMeta *meta in _instances.allValues) {
        [self sendCreateForMeta:meta];
    }
}

#pragma mark - WKScriptMessageHandler (from flash_shim.js)

- (void)userContentController:(WKUserContentController *)userContentController
      didReceiveScriptMessage:(WKScriptMessage *)message {
    if (![message.body isKindOfClass:[NSDictionary class]]) return;
    NSDictionary *body = message.body;
    NSString *cmd = body[@"cmd"];
    NSString *instId = body[@"instanceId"];
    if (!cmd || !instId) return;

    if ([cmd isEqualToString:@"create"]) {
        NSDictionary *geom = body[@"geom"] ?: @{};
        MFInstanceMeta *meta = [[MFInstanceMeta alloc] init];
        meta.instanceId = instId;
        meta.srcURL = body[@"srcURL"] ?: @"";
        meta.pageURL = body[@"pageURL"] ?: (_webView.URL.absoluteString ?: @"");
        meta.frameInfo = message.frameInfo;
        meta.params = body[@"params"] ?: @{};
        meta.env = body[@"env"] ?: @{};
        meta.geom = geom;
        _instances[instId] = meta;

        [self sendCreateForMeta:meta];
        [self publishStatus];
    } else if ([cmd isEqualToString:@"geometry"]) {
        MFInstanceMeta *meta = _instances[instId];
        NSDictionary *geom = body[@"geom"];
        if (meta && geom) {
            meta.geom = geom;
            [_overlayManager updateGeometryForInstanceId:instId geometry:geom];
        }
    } else if ([cmd isEqualToString:@"destroy"]) {
        [_streamProxy cancelStreamsForInstanceId:instId];
        [_overlayManager removeViewForInstanceId:instId];
        [_instances removeObjectForKey:instId];
        [_helperManager.transport sendType:MFMsgDestroyInstance requestId:0 json:@{@"instanceId": instId} binary:nil];
        [self publishStatus];
    }
}

#pragma mark - Helper IPC Message Handler

- (NSString *)jsStringLiteral:(NSString *)str {
    NSData *d = [NSJSONSerialization dataWithJSONObject:@[str ?: @""] options:0 error:nil];
    NSString *arr = [[NSString alloc] initWithData:d encoding:NSUTF8StringEncoding];
    return (arr.length >= 2) ? [arr substringWithRange:NSMakeRange(1, arr.length - 2)] : @"\"\"";
}

- (void)handleHelperMessage:(MFIPCMessage *)msg {
    NSDictionary *j = msg.json ?: @{};
    NSString *instId = j[@"instanceId"];

    switch (msg.type) {
        case MFMsgInstanceReady: {
            MFInstanceMeta *meta = instId ? _instances[instId] : nil;
            if (!meta || ![j[@"ok"] boolValue]) return;
            uint32_t cid = [j[@"contextId"] unsignedIntValue];
            NSString *renderMode = j[@"renderMode"] ?: @"calayerhost";
            meta.contextId = cid;

            [_overlayManager createOrUpdateViewForInstanceId:instId
                                                   contextId:cid
                                                  renderMode:renderMode
                                                    geometry:meta.geom];
            [self publishStatus];

            // Start streaming main SWF payload to the plugin
            if (meta.srcURL.length > 0) {
                NSURL *base = meta.pageURL.length > 0 ? [NSURL URLWithString:meta.pageURL] : _webView.URL;
                [_streamProxy fetchURL:meta.srcURL
                         forInstanceId:instId
                               baseURL:base
                                method:@"GET"
                              postBody:nil
                            wantNotify:NO
                              notifyId:0];
            }
            break;
        }
        case MFMsgFrameReady: {
            if (!instId || !msg.binary) return;
            [_overlayManager updateBitmapFrameForInstanceId:instId
                                                     pixels:msg.binary
                                                 pixelWidth:[j[@"pixelWidth"] intValue]
                                                pixelHeight:[j[@"pixelHeight"] intValue]
                                                bytesPerRow:[j[@"bytesPerRow"] unsignedLongValue]];
            break;
        }
        case MFMsgGetURL:
        case MFMsgPostURL: {
            if (!instId) return;
            NSString *urlStr = j[@"url"] ?: @"";
            NSString *target = j[@"target"] ?: @"";
            BOOL wantNotify = [j[@"wantNotify"] boolValue];
            uint64_t notifyId = [j[@"notifyId"] unsignedLongLongValue];
            MFInstanceMeta *meta = _instances[instId];
            NSURL *base = meta.pageURL.length > 0 ? [NSURL URLWithString:meta.pageURL] : _webView.URL;

            if (target.length > 0 && ([target isEqualToString:@"_self"] || [target isEqualToString:@"_top"] ||
                                      [target isEqualToString:@"_blank"] || [target isEqualToString:@"_parent"])) {
                NSURL *resolved = base ? [NSURL URLWithString:urlStr relativeToURL:base].absoluteURL : [NSURL URLWithString:urlStr];
                if (resolved) {
                    if (wantNotify) {
                        [_helperManager.transport sendType:MFMsgURLNotify requestId:0 json:@{
                            @"instanceId": instId, @"notifyId": @(notifyId),
                            @"url": resolved.absoluteString, @"reason": @(0)
                        } binary:nil];
                    }
                    [_webView loadRequest:[NSURLRequest requestWithURL:resolved]];
                }
                return;
            }

            [_streamProxy fetchURL:urlStr
                     forInstanceId:instId
                           baseURL:base
                            method:(msg.type == MFMsgPostURL ? @"POST" : @"GET")
                          postBody:msg.binary
                        wantNotify:wantNotify
                          notifyId:notifyId];
            break;
        }
        case MFMsgGetCookiesForURL: {
            NSString *urlStr = j[@"url"] ?: @"";
            uint32_t reqId = msg.requestId;
            NSURL *targetURL = [NSURL URLWithString:urlStr];
            WKHTTPCookieStore *store = _webView.configuration.websiteDataStore.httpCookieStore;
            __weak typeof(self) weakSelf = self;
            void (^replyCookies)(NSArray<NSHTTPCookie *> *) = ^(NSArray<NSHTTPCookie *> *wkCookies) {
                __strong typeof(weakSelf) s = weakSelf;
                if (!s) return;
                NSMutableDictionary<NSString *, NSHTTPCookie *> *merged = [NSMutableDictionary dictionary];
                if (targetURL) {
                    for (NSHTTPCookie *c in [[NSHTTPCookieStorage sharedHTTPCookieStorage] cookiesForURL:targetURL] ?: @[]) {
                        merged[c.name] = c;
                    }
                    NSString *host = targetURL.host.lowercaseString ?: @"";
                    NSString *path = targetURL.path.length > 0 ? targetURL.path : @"/";
                    for (NSHTTPCookie *c in wkCookies) {
                        NSString *dom = c.domain.lowercaseString ?: @"";
                        if ([dom hasPrefix:@"."]) dom = [dom substringFromIndex:1];
                        if (([host isEqualToString:dom] || [host hasSuffix:[@"." stringByAppendingString:dom]]) &&
                            (c.path.length == 0 || [path hasPrefix:c.path])) {
                            merged[c.name] = c;
                        }
                    }
                }
                NSString *cookieHeader = [NSHTTPCookie requestHeaderFieldsWithCookies:merged.allValues][@"Cookie"] ?: @"";
                [s->_helperManager.transport sendType:MFMsgGetCookiesForURLReply
                                            requestId:reqId
                                                 json:@{@"cookies": cookieHeader}
                                               binary:nil];
            };
            if (store && targetURL) {
                [store getAllCookies:^(NSArray<NSHTTPCookie *> *cookies) { replyCookies(cookies ?: @[]); }];
            } else {
                replyCookies(@[]);
            }
            break;
        }
        case MFMsgJSEval: {
            NSString *script = j[@"script"] ?: @"";
            uint32_t reqId = msg.requestId;
            MFInstanceMeta *meta = instId ? _instances[instId] : nil;
            if (getenv("MACFLASH_DEBUG")) {
                fprintf(stderr, "[Host][JSEVAL] inst=%s frame=%s script=%.120s\n",
                        (instId ?: @"").UTF8String,
                        meta.frameInfo ? (meta.frameInfo.isMainFrame ? "main" : "subframe") : "default",
                        script.UTF8String);
            }
            NSString *wrapped = [NSString stringWithFormat:@"window.__macflashEvalWrapped(%@)", [self jsStringLiteral:script]];
            __weak typeof(self) weakSelf = self;
            void (^finish)(id, NSError *) = ^(id res, NSError *err) {
                __strong typeof(weakSelf) s = weakSelf;
                if (!s) return;
                NSDictionary *reply = @{@"ok": @NO, @"result": @{@"t": @"void"}};
                if (!err && [res isKindOfClass:[NSString class]]) {
                    NSData *d = [(NSString *)res dataUsingEncoding:NSUTF8StringEncoding];
                    id parsed = d ? [NSJSONSerialization JSONObjectWithData:d options:0 error:nil] : nil;
                    if ([parsed isKindOfClass:[NSDictionary class]]) reply = parsed;
                }
                [s->_helperManager.transport sendType:MFMsgJSEvalReply requestId:reqId json:reply binary:nil];
            };
            if (meta.frameInfo) {
                [_webView evaluateJavaScript:wrapped
                                     inFrame:meta.frameInfo
                              inContentWorld:WKContentWorld.pageWorld
                           completionHandler:finish];
            } else {
                [_webView evaluateJavaScript:wrapped completionHandler:finish];
            }
            break;
        }
        default:
            break;
    }
}

#pragma mark - WKUIDelegate (Synchronous JS -> Flash Prompt Trampoline)

- (NSString *)waitForFlashInvokeOrTrampolineForCallId:(uint32_t)callId {
    MFIPCMessage *reply = [_helperManager.transport waitForReplyToRequestId:callId
                                                              matchingTypes:@[@(MFMsgFlashInvokeReply), @(MFMsgTrampolineEval)]
                                                                    timeout:5.0
                                                           reentrantHandler:^(MFIPCMessage *incoming) {
        if (incoming.type != MFMsgJSEval) {
            [self handleHelperMessage:incoming];
        }
    }];
    if (!reply) {
        return @"{\"ok\":false,\"error\":\"timeout\"}";
    }
    NSDictionary *outObj = nil;
    if (reply.type == MFMsgTrampolineEval) {
        outObj = @{
            @"trampolineEval": reply.json[@"script"] ?: @"",
            @"callId": @(callId),
            @"evalReqId": reply.json[@"evalReqId"] ?: @(0)
        };
    } else {
        outObj = @{
            @"done": @YES,
            @"ok": reply.json[@"ok"] ?: @NO,
            @"result": reply.json[@"result"] ?: @{@"t": @"void"}
        };
    }
    NSData *d = [NSJSONSerialization dataWithJSONObject:outObj options:0 error:nil];
    return d ? [[NSString alloc] initWithData:d encoding:NSUTF8StringEncoding] : @"{\"ok\":false}";
}

- (void)webView:(WKWebView *)webView
runJavaScriptTextInputPanelWithPrompt:(NSString *)prompt
    defaultText:(nullable NSString *)defaultText
initiatedByFrame:(WKFrameInfo *)frame
completionHandler:(void (^)(NSString * _Nullable))completionHandler {
    static NSString *const kRpcPrefix = @"__macflash_rpc__:";
    static NSString *const kTrampPrefix = @"__macflash_rpc_trampoline__:";
    static NSString *const kHasPrefix = @"__macflash_has__:";

    if ([prompt hasPrefix:kHasPrefix]) {
        NSString *jsonStr = [prompt substringFromIndex:kHasPrefix.length];
        NSDictionary *req = [NSJSONSerialization JSONObjectWithData:[jsonStr dataUsingEncoding:NSUTF8StringEncoding] options:0 error:nil];
        if (![req isKindOfClass:[NSDictionary class]] || !_helperManager.transport.isConnected) {
            completionHandler(@"0");
            return;
        }
        MFIPCMessage *rep = [_helperManager.transport sendSyncType:MFMsgFlashHasMember
                                                              json:req
                                                            binary:nil
                                                         replyType:MFMsgFlashHasMemberReply
                                                           timeout:1.0
                                                  reentrantHandler:^(MFIPCMessage *incoming) {
            if (incoming.type != MFMsgJSEval) [self handleHelperMessage:incoming];
        }];
        completionHandler([rep.json[@"has"] boolValue] ? @"1" : @"0");
        return;
    }

    if ([prompt hasPrefix:kRpcPrefix]) {
        NSString *jsonStr = [prompt substringFromIndex:kRpcPrefix.length];
        NSDictionary *req = [NSJSONSerialization JSONObjectWithData:[jsonStr dataUsingEncoding:NSUTF8StringEncoding] options:0 error:nil];
        if (![req isKindOfClass:[NSDictionary class]] || !_helperManager.transport.isConnected) {
            completionHandler(@"{\"ok\":false}");
            return;
        }
        uint32_t callId = [_helperManager.transport nextRequestId];
        [_helperManager.transport sendType:MFMsgFlashInvoke requestId:callId json:req binary:nil];
        completionHandler([self waitForFlashInvokeOrTrampolineForCallId:callId]);
        return;
    }

    if ([prompt hasPrefix:kTrampPrefix]) {
        NSString *jsonStr = [prompt substringFromIndex:kTrampPrefix.length];
        NSDictionary *rep = [NSJSONSerialization JSONObjectWithData:[jsonStr dataUsingEncoding:NSUTF8StringEncoding] options:0 error:nil];
        if (![rep isKindOfClass:[NSDictionary class]] || !_helperManager.transport.isConnected) {
            completionHandler(@"{\"ok\":false}");
            return;
        }
        uint32_t callId = [rep[@"callId"] unsignedIntValue];
        uint32_t evalReqId = [rep[@"evalReqId"] unsignedIntValue];
        [_helperManager.transport sendType:MFMsgTrampolineEvalReply
                                 requestId:evalReqId
                                      json:@{
                                          @"ok": rep[@"ok"] ?: @NO,
                                          @"result": rep[@"result"] ?: @{@"t": @"void"}
                                      }
                                    binary:nil];
        completionHandler([self waitForFlashInvokeOrTrampolineForCallId:callId]);
        return;
    }

    // Standard webpage prompt() dialog fallback
    NSAlert *alert = [[NSAlert alloc] init];
    alert.messageText = prompt ?: @"";
    NSTextField *input = [[NSTextField alloc] initWithFrame:NSMakeRect(0, 0, 260, 24)];
    input.stringValue = defaultText ?: @"";
    alert.accessoryView = input;
    [alert addButtonWithTitle:@"OK"];
    [alert addButtonWithTitle:@"Cancel"];
    NSModalResponse resp = [alert runModal];
    completionHandler(resp == NSAlertFirstButtonReturn ? input.stringValue : nil);
}

- (nullable WKWebView *)webView:(WKWebView *)webView
 createWebViewWithConfiguration:(WKWebViewConfiguration *)configuration
            forNavigationAction:(WKNavigationAction *)navigationAction
                 windowFeatures:(WKWindowFeatures *)windowFeatures {
    // Support popup windows (e.g. 4399 / QQ / WeChat OAuth login popups sharing cookies)
    CGFloat w = windowFeatures.width ? MAX(420.0, windowFeatures.width.doubleValue) : 640.0;
    CGFloat h = windowFeatures.height ? MAX(360.0, windowFeatures.height.doubleValue) : 520.0;
    NSWindow *popup = [[NSWindow alloc] initWithContentRect:NSMakeRect(220, 180, w, h)
                                                  styleMask:(NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskResizable)
                                                    backing:NSBackingStoreBuffered
                                                      defer:NO];
    popup.title = navigationAction.request.URL.host ?: @"Login / Popup";
    popup.releasedWhenClosed = NO;

    WKWebView *popupWeb = [[WKWebView alloc] initWithFrame:popup.contentView.bounds configuration:configuration];
    popupWeb.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    popupWeb.UIDelegate = self;
    [popup.contentView addSubview:popupWeb];
    [_popupWindows addObject:popup];
    [popup makeKeyAndOrderFront:nil];
    return popupWeb;
}

- (void)webViewDidClose:(WKWebView *)webView {
    NSWindow *w = webView.window;
    if (w && [_popupWindows containsObject:w]) {
        [_popupWindows removeObject:w];
        [w close];
    }
}

- (void)webView:(WKWebView *)webView runJavaScriptAlertPanelWithMessage:(NSString *)message
initiatedByFrame:(WKFrameInfo *)frame completionHandler:(void (^)(void))completionHandler {
    NSAlert *alert = [[NSAlert alloc] init];
    alert.messageText = message ?: @"";
    [alert addButtonWithTitle:@"OK"];
    [alert runModal];
    completionHandler();
}

- (void)webView:(WKWebView *)webView runJavaScriptConfirmPanelWithMessage:(NSString *)message
initiatedByFrame:(WKFrameInfo *)frame completionHandler:(void (^)(BOOL))completionHandler {
    NSAlert *alert = [[NSAlert alloc] init];
    alert.messageText = message ?: @"";
    [alert addButtonWithTitle:@"OK"];
    [alert addButtonWithTitle:@"Cancel"];
    completionHandler([alert runModal] == NSAlertFirstButtonReturn);
}

@end
