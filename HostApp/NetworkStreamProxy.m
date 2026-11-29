#import "NetworkStreamProxy.h"
#import "../Shared/IPCProtocol.h"

static NSString *guessMimeTypeForPath(NSString *path) {
    NSString *ext = path.pathExtension.lowercaseString;
    if ([ext isEqualToString:@"swf"])  return @"application/x-shockwave-flash";
    if ([ext isEqualToString:@"xml"])  return @"application/xml";
    if ([ext isEqualToString:@"json"]) return @"application/json";
    if ([ext isEqualToString:@"txt"])  return @"text/plain";
    if ([ext isEqualToString:@"html"] || [ext isEqualToString:@"htm"]) return @"text/html";
    if ([ext isEqualToString:@"js"])   return @"application/javascript";
    if ([ext isEqualToString:@"css"])  return @"text/css";
    if ([ext isEqualToString:@"png"])  return @"image/png";
    if ([ext isEqualToString:@"jpg"] || [ext isEqualToString:@"jpeg"]) return @"image/jpeg";
    if ([ext isEqualToString:@"gif"])  return @"image/gif";
    if ([ext isEqualToString:@"mp3"])  return @"audio/mpeg";
    if ([ext isEqualToString:@"mp4"])  return @"video/mp4";
    return @"application/octet-stream";
}

// Parse NPAPI NPN_PostURL buffer which may start with "Header: Value\r\n...\r\n\r\n<Body>"
static void applyNPAPIPostPayload(NSMutableURLRequest *req, NSData *rawPost) {
    if (rawPost.length == 0) return;

    const uint8_t *bytes = (const uint8_t *)rawPost.bytes;
    NSUInteger len = rawPost.length;
    NSUInteger sepPos = NSNotFound;
    NSUInteger sepLen = 0;

    // Look for header/body separator within the first 8KB
    NSUInteger scanLimit = MIN(len, (NSUInteger)8192);
    for (NSUInteger i = 0; i + 1 < scanLimit; i++) {
        if (i + 3 < scanLimit && bytes[i] == '\r' && bytes[i+1] == '\n' && bytes[i+2] == '\r' && bytes[i+3] == '\n') {
            sepPos = i;
            sepLen = 4;
            break;
        }
        if (bytes[i] == '\n' && bytes[i+1] == '\n') {
            sepPos = i;
            sepLen = 2;
            break;
        }
    }

    BOOL parsedHeaders = NO;
    if (sepPos != NSNotFound && sepPos > 0) {
        NSString *hdrText = [[NSString alloc] initWithBytes:bytes length:sepPos encoding:NSUTF8StringEncoding];
        if (hdrText.length > 0) {
            NSArray<NSString *> *lines = [hdrText componentsSeparatedByCharactersInSet:[NSCharacterSet newlineCharacterSet]];
            NSMutableDictionary<NSString *, NSString *> *parsed = [NSMutableDictionary dictionary];
            BOOL allValid = YES;
            for (NSString *rawLine in lines) {
                if (rawLine.length == 0) continue;
                NSRange colon = [rawLine rangeOfString:@":"];
                if (colon.location == NSNotFound || colon.location == 0) {
                    allValid = NO;
                    break;
                }
                NSString *k = [[rawLine substringToIndex:colon.location] stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceCharacterSet]];
                NSString *v = [[rawLine substringFromIndex:colon.location + 1] stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceCharacterSet]];
                if (k.length == 0 || [k rangeOfCharacterFromSet:[NSCharacterSet whitespaceCharacterSet]].location != NSNotFound) {
                    allValid = NO;
                    break;
                }
                parsed[k] = v;
            }
            if (allValid && parsed.count > 0) {
                parsedHeaders = YES;
                [parsed enumerateKeysAndObjectsUsingBlock:^(NSString *k, NSString *v, BOOL *stop) {
                    if (![k.lowercaseString isEqualToString:@"content-length"]) {
                        [req setValue:v forHTTPHeaderField:k];
                    }
                }];
                NSUInteger bodyStart = sepPos + sepLen;
                if (bodyStart < len) {
                    req.HTTPBody = [rawPost subdataWithRange:NSMakeRange(bodyStart, len - bodyStart)];
                } else {
                    req.HTTPBody = [NSData data];
                }
            }
        }
    }

    if (!parsedHeaders) {
        req.HTTPBody = rawPost;
        if (![req valueForHTTPHeaderField:@"Content-Type"]) {
            [req setValue:@"application/x-www-form-urlencoded" forHTTPHeaderField:@"Content-Type"];
        }
    }
}

@interface MFStreamTaskContext : NSObject
@property (nonatomic, copy) NSString *streamId;
@property (nonatomic, copy) NSString *instanceId;
@property (nonatomic, copy) NSString *urlString;
@property (nonatomic, assign) BOOL wantNotify;
@property (nonatomic, assign) uint64_t notifyId;
@property (nonatomic, assign) BOOL opened;
@property (nonatomic, strong, nullable) NSURLSessionDataTask *dataTask;
@end
@implementation MFStreamTaskContext
@end

@interface MFNetworkStreamProxy () <NSURLSessionDataDelegate, WKHTTPCookieStoreObserver> {
    __weak MFIPCTransport *_transport;
    __weak WKWebView *_webView;
    NSURLSession *_session;
    NSMutableDictionary<NSNumber *, MFStreamTaskContext *> *_tasksById;
    uint64_t _streamSeq;
    NSArray<NSHTTPCookie *> *_cachedWKCookies;
    BOOL _hasCachedWKCookies;
}
@end

@implementation MFNetworkStreamProxy

- (instancetype)initWithTransport:(MFIPCTransport *)transport webView:(WKWebView *)webView {
    self = [super init];
    if (self) {
        _transport = transport;
        _webView = webView;
        _tasksById = [NSMutableDictionary dictionary];
        _streamSeq = 1;
        _cachedWKCookies = @[];
        NSURLSessionConfiguration *cfg = [NSURLSessionConfiguration defaultSessionConfiguration];
        cfg.HTTPShouldSetCookies = YES;
        cfg.HTTPCookieAcceptPolicy = NSHTTPCookieAcceptPolicyAlways;
        _session = [NSURLSession sessionWithConfiguration:cfg delegate:self delegateQueue:[NSOperationQueue mainQueue]];

        WKHTTPCookieStore *cookieStore = webView.configuration.websiteDataStore.httpCookieStore;
        if (cookieStore) {
            [cookieStore addObserver:self];
            [self refreshCachedWKCookies];
        }
    }
    return self;
}

- (void)dealloc {
    [_webView.configuration.websiteDataStore.httpCookieStore removeObserver:self];
}

- (void)cookiesDidChangeInCookieStore:(WKHTTPCookieStore *)cookieStore {
    [self refreshCachedWKCookies];
}

- (void)refreshCachedWKCookies {
    WKHTTPCookieStore *cookieStore = _webView.configuration.websiteDataStore.httpCookieStore;
    if (!cookieStore) return;
    __weak typeof(self) weakSelf = self;
    [cookieStore getAllCookies:^(NSArray<NSHTTPCookie *> *cookies) {
        __strong typeof(weakSelf) s = weakSelf;
        if (!s) return;
        s->_cachedWKCookies = cookies ? [cookies copy] : @[];
        s->_hasCachedWKCookies = YES;
    }];
}

- (nullable NSURL *)resolveURLString:(NSString *)urlString relativeTo:(nullable NSURL *)baseURL {
    if (urlString.length == 0) return nil;
    NSString *candidate = urlString;
    if ([candidate hasPrefix:@"//"]) {
        NSString *scheme = baseURL.scheme.length > 0 ? baseURL.scheme : @"https";
        candidate = [NSString stringWithFormat:@"%@:%@", scheme, candidate];
    }
    NSURL *u = baseURL ? [NSURL URLWithString:candidate relativeToURL:baseURL].absoluteURL
                       : [NSURL URLWithString:candidate];
    if (!u) {
        NSString *encoded = [candidate stringByAddingPercentEncodingWithAllowedCharacters:[NSCharacterSet URLFragmentAllowedCharacterSet]];
        u = baseURL ? [NSURL URLWithString:encoded relativeToURL:baseURL].absoluteURL
                    : [NSURL URLWithString:encoded];
    }
    return u;
}

- (void)fetchURL:(NSString *)urlString
   forInstanceId:(NSString *)instanceId
         baseURL:(nullable NSURL *)baseURL
          method:(NSString *)method
        postBody:(nullable NSData *)postBody
      wantNotify:(BOOL)wantNotify
        notifyId:(uint64_t)notifyId {
    if (!urlString.length || !_transport.isConnected) return;

    NSURL *resolved = [self resolveURLString:urlString relativeTo:baseURL];
    if (!resolved) {
        if (wantNotify) {
            [_transport sendType:MFMsgURLNotify requestId:0 json:@{
                @"instanceId": instanceId, @"notifyId": @(notifyId),
                @"url": urlString, @"reason": @(1)
            } binary:nil];
        }
        return;
    }

    NSString *streamId = [NSString stringWithFormat:@"st_%llu", _streamSeq++];
    if (resolved.isFileURL) {
        [self streamLocalFileURL:resolved
                        streamId:streamId
                      instanceId:instanceId
                      wantNotify:wantNotify
                        notifyId:notifyId];
        return;
    }

    WKHTTPCookieStore *cookieStore = _webView.configuration.websiteDataStore.httpCookieStore;
    void (^launchRequest)(NSArray<NSHTTPCookie *> *) = ^(NSArray<NSHTTPCookie *> *wkCookies) {
        NSMutableURLRequest *req = [NSMutableURLRequest requestWithURL:resolved];
        req.HTTPMethod = method ?: @"GET";
        req.HTTPShouldHandleCookies = NO; // We merge WK + shared cookies explicitly below
        if ([req.HTTPMethod isEqualToString:@"POST"] && postBody.length > 0) {
            applyNPAPIPostPayload(req, postBody);
        }
        if (baseURL.absoluteString.length > 0 && ![req valueForHTTPHeaderField:@"Referer"]) {
            [req setValue:baseURL.absoluteString forHTTPHeaderField:@"Referer"];
        }
        if (![req valueForHTTPHeaderField:@"User-Agent"]) {
            [req setValue:@"Mozilla/5.0 (Macintosh; Intel Mac OS X 10_15_7) AppleWebKit/605.1.15 (KHTML, like Gecko) Version/13.1.2 Safari/605.1.15"
       forHTTPHeaderField:@"User-Agent"];
        }

        // Merge cookies from NSHTTPCookieStorage + WKHTTPCookieStore (WK takes priority)
        NSMutableDictionary<NSString *, NSHTTPCookie *> *merged = [NSMutableDictionary dictionary];
        NSArray<NSHTTPCookie *> *shared = [[NSHTTPCookieStorage sharedHTTPCookieStorage] cookiesForURL:resolved] ?: @[];
        for (NSHTTPCookie *c in shared) merged[c.name] = c;

        NSString *host = resolved.host.lowercaseString ?: @"";
        NSString *path = resolved.path.length > 0 ? resolved.path : @"/";
        for (NSHTTPCookie *c in wkCookies) {
            NSString *dom = c.domain.lowercaseString ?: @"";
            if ([dom hasPrefix:@"."]) dom = [dom substringFromIndex:1];
            BOOL hostMatch = ([host isEqualToString:dom] || [host hasSuffix:[@"." stringByAppendingString:dom]]);
            BOOL pathMatch = (c.path.length == 0 || [path hasPrefix:c.path]);
            BOOL secureMatch = (!c.isSecure || [resolved.scheme.lowercaseString isEqualToString:@"https"]);
            if (hostMatch && pathMatch && secureMatch) {
                merged[c.name] = c;
            }
        }
        if (merged.count > 0) {
            NSDictionary *hdrs = [NSHTTPCookie requestHeaderFieldsWithCookies:merged.allValues];
            for (NSString *k in hdrs) [req setValue:hdrs[k] forHTTPHeaderField:k];
        }

        if (getenv("MACFLASH_DEBUG")) {
            fprintf(stderr, "[Host][NET] %s %s (post=%lu bytes, cookies=%lu)\n",
                    req.HTTPMethod.UTF8String, resolved.absoluteString.UTF8String,
                    (unsigned long)req.HTTPBody.length, (unsigned long)merged.count);
        }

        MFStreamTaskContext *ctx = [[MFStreamTaskContext alloc] init];
        ctx.streamId = streamId;
        ctx.instanceId = instanceId;
        ctx.urlString = resolved.absoluteString;
        ctx.wantNotify = wantNotify;
        ctx.notifyId = notifyId;

        NSURLSessionDataTask *task = [self->_session dataTaskWithRequest:req];
        ctx.dataTask = task;
        self->_tasksById[@(task.taskIdentifier)] = ctx;
        [task resume];
    };

    if (_hasCachedWKCookies) {
        launchRequest(_cachedWKCookies);
    } else if (cookieStore) {
        [cookieStore getAllCookies:^(NSArray<NSHTTPCookie *> *cookies) {
            self->_cachedWKCookies = cookies ? [cookies copy] : @[];
            self->_hasCachedWKCookies = YES;
            launchRequest(self->_cachedWKCookies);
        }];
    } else {
        launchRequest(@[]);
    }
}

- (void)streamLocalFileURL:(NSURL *)fileURL
                  streamId:(NSString *)streamId
                instanceId:(NSString *)instanceId
                wantNotify:(BOOL)wantNotify
                  notifyId:(uint64_t)notifyId {
    NSData *data = [NSData dataWithContentsOfURL:fileURL];
    if (!data) {
        if (wantNotify) {
            [_transport sendType:MFMsgURLNotify requestId:0 json:@{
                @"instanceId": instanceId, @"notifyId": @(notifyId),
                @"url": fileURL.absoluteString, @"reason": @(1)
            } binary:nil];
        }
        return;
    }

    NSString *mime = guessMimeTypeForPath(fileURL.path);
    [_transport sendType:MFMsgStreamOpen requestId:0 json:@{
        @"instanceId": instanceId,
        @"streamId": streamId,
        @"url": fileURL.absoluteString,
        @"mimeType": mime,
        @"totalLength": @(data.length),
        @"lastModified": @(0),
        @"headers": [NSString stringWithFormat:@"HTTP/1.1 200 OK\r\nContent-Type: %@\r\nContent-Length: %lu\r\n\r\n",
                     mime, (unsigned long)data.length],
        @"wantNotify": @(wantNotify),
        @"notifyId": @(notifyId)
    } binary:nil];

    const NSUInteger chunkSize = 65536;
    for (NSUInteger offset = 0; offset < data.length; offset += chunkSize) {
        NSUInteger len = MIN(chunkSize, data.length - offset);
        NSData *slice = [data subdataWithRange:NSMakeRange(offset, len)];
        [_transport sendType:MFMsgStreamData requestId:0 json:@{
            @"instanceId": instanceId,
            @"streamId": streamId
        } binary:slice];
    }

    [_transport sendType:MFMsgStreamEnd requestId:0 json:@{
        @"instanceId": instanceId,
        @"streamId": streamId,
        @"reason": @(0)
    } binary:nil];
}

#pragma mark - NSURLSessionDataDelegate

- (void)URLSession:(NSURLSession *)session
          dataTask:(NSURLSessionDataTask *)dataTask
didReceiveResponse:(NSURLResponse *)response
 completionHandler:(void (^)(NSURLSessionResponseDisposition))completionHandler {
    MFStreamTaskContext *ctx = _tasksById[@(dataTask.taskIdentifier)];
    if (!ctx) {
        completionHandler(NSURLSessionResponseCancel);
        return;
    }

    NSString *mime = response.MIMEType.length > 0 ? response.MIMEType : guessMimeTypeForPath(response.URL.path ?: @"");
    long long expected = response.expectedContentLength > 0 ? response.expectedContentLength : 0;
    NSMutableString *hdrBuf = [NSMutableString string];
    if ([response isKindOfClass:[NSHTTPURLResponse class]]) {
        NSHTTPURLResponse *http = (NSHTTPURLResponse *)response;
        [hdrBuf appendFormat:@"HTTP/1.1 %ld OK\r\n", (long)http.statusCode];
        [http.allHeaderFields enumerateKeysAndObjectsUsingBlock:^(id key, id obj, BOOL *stop) {
            [hdrBuf appendFormat:@"%@: %@\r\n", key, obj];
        }];
        [hdrBuf appendString:@"\r\n"];

        // Sync response Set-Cookie headers back to both NSHTTPCookieStorage and WKHTTPCookieStore
        if (http.URL) {
            NSArray<NSHTTPCookie *> *respCookies = [NSHTTPCookie cookiesWithResponseHeaderFields:http.allHeaderFields forURL:http.URL];
            if (respCookies.count > 0) {
                [[NSHTTPCookieStorage sharedHTTPCookieStorage] setCookies:respCookies forURL:http.URL mainDocumentURL:http.URL];
                WKHTTPCookieStore *store = _webView.configuration.websiteDataStore.httpCookieStore;
                for (NSHTTPCookie *c in respCookies) {
                    [store setCookie:c completionHandler:nil];
                }
            }
        }
    }

    ctx.opened = YES;
    [_transport sendType:MFMsgStreamOpen requestId:0 json:@{
        @"instanceId": ctx.instanceId,
        @"streamId": ctx.streamId,
        @"url": response.URL.absoluteString ?: ctx.urlString,
        @"mimeType": mime,
        @"totalLength": @(expected),
        @"lastModified": @(0),
        @"headers": hdrBuf,
        @"wantNotify": @(ctx.wantNotify),
        @"notifyId": @(ctx.notifyId)
    } binary:nil];
    completionHandler(NSURLSessionResponseAllow);
}

- (void)URLSession:(NSURLSession *)session dataTask:(NSURLSessionDataTask *)dataTask didReceiveData:(NSData *)data {
    MFStreamTaskContext *ctx = _tasksById[@(dataTask.taskIdentifier)];
    if (!ctx || !ctx.opened || data.length == 0) return;
    [_transport sendType:MFMsgStreamData requestId:0 json:@{
        @"instanceId": ctx.instanceId,
        @"streamId": ctx.streamId
    } binary:data];
}

- (void)URLSession:(NSURLSession *)session task:(NSURLSessionTask *)task didCompleteWithError:(nullable NSError *)error {
    MFStreamTaskContext *ctx = _tasksById[@(task.taskIdentifier)];
    if (!ctx) return;
    [_tasksById removeObjectForKey:@(task.taskIdentifier)];

    int reason = error ? 1 : 0;
    if (ctx.opened) {
        [_transport sendType:MFMsgStreamEnd requestId:0 json:@{
            @"instanceId": ctx.instanceId,
            @"streamId": ctx.streamId,
            @"reason": @(reason)
        } binary:nil];
    } else if (ctx.wantNotify) {
        [_transport sendType:MFMsgURLNotify requestId:0 json:@{
            @"instanceId": ctx.instanceId,
            @"notifyId": @(ctx.notifyId),
            @"url": ctx.urlString,
            @"reason": @(reason)
        } binary:nil];
    }
}

- (void)cancelStreamsForInstanceId:(NSString *)instanceId {
    for (NSNumber *tid in [_tasksById.allKeys copy]) {
        MFStreamTaskContext *ctx = _tasksById[tid];
        if ([ctx.instanceId isEqualToString:instanceId]) {
            [ctx.dataTask cancel];
            [_tasksById removeObjectForKey:tid];
        }
    }
}

- (void)cancelAll {
    for (MFStreamTaskContext *ctx in _tasksById.allValues) {
        [ctx.dataTask cancel];
    }
    [_tasksById removeAllObjects];
}

@end
