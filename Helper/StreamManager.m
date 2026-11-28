#import "StreamManager.h"
#import "PluginInstance.h"
#import "PluginLoader.h"
#import "NPRuntimeBridge.h"
#import "../Shared/IPCTransport.h"

@interface MFActiveStream : NSObject {
@public
    NPStream _npStream;
}
@property (nonatomic, copy) NSString *streamId;
@property (nonatomic, copy) NSString *url;
@property (nonatomic, copy) NSString *mimeType;
@property (nonatomic, copy) NSString *headers;
@property (nonatomic, assign) uint16_t stype;
@property (nonatomic, assign) int32_t offset;
@property (nonatomic, assign) uint64_t notifyId;
@property (nonatomic, assign) void *notifyData;
@property (nonatomic, assign) BOOL wantNotify;
@property (nonatomic, assign) BOOL closed;
@property (nonatomic, copy, nullable) NSString *tempFilePath;
@property (nonatomic, strong, nullable) NSFileHandle *tempFileHandle;
@end

@implementation MFActiveStream {
    char *_urlCStr;
    char *_headersCStr;
}

- (void)prepareCStorage {
    if (_urlCStr) free(_urlCStr);
    if (_headersCStr) free(_headersCStr);
    _urlCStr = strdup((_url ?: @"").UTF8String);
    _headersCStr = _headers.length > 0 ? strdup(_headers.UTF8String) : NULL;
    _npStream.url = _urlCStr;
    _npStream.headers = _headersCStr;
    _npStream.notifyData = _notifyData;
    _npStream.ndata = (__bridge void *)self;
}

- (void)cleanupTempFile {
    if (_tempFileHandle) {
        [_tempFileHandle closeFile];
        _tempFileHandle = nil;
    }
    if (_tempFilePath) {
        [[NSFileManager defaultManager] removeItemAtPath:_tempFilePath error:nil];
        _tempFilePath = nil;
    }
}

- (void)dealloc {
    [self cleanupTempFile];
    if (_urlCStr) free(_urlCStr);
    if (_headersCStr) free(_headersCStr);
}

@end

@interface MFStreamManager () {
    __weak MFPluginInstance *_instance;
    NSMutableDictionary<NSString *, MFActiveStream *> *_streams;
    NSMutableDictionary<NSNumber *, NSValue *> *_pendingNotifyData;
    NSMutableDictionary<NSNumber *, NSString *> *_pendingNotifyURLs;
    uint64_t _nextNotifyId;
}
@end

@implementation MFStreamManager

- (instancetype)initWithInstance:(MFPluginInstance *)instance {
    self = [super init];
    if (self) {
        _instance = instance;
        _streams = [NSMutableDictionary dictionary];
        _pendingNotifyData = [NSMutableDictionary dictionary];
        _pendingNotifyURLs = [NSMutableDictionary dictionary];
        _nextNotifyId = 1;
    }
    return self;
}

- (uint64_t)registerNotifyData:(void *)notifyData url:(NSString *)url {
    uint64_t nid = _nextNotifyId++;
    _pendingNotifyData[@(nid)] = [NSValue valueWithPointer:notifyData];
    _pendingNotifyURLs[@(nid)] = url ?: @"";
    return nid;
}

- (void)deliverURLNotifyForId:(uint64_t)notifyId url:(nullable NSString *)url reason:(NPReason)reason {
    MFPluginInstance *inst = _instance;
    if (!inst || inst.destroyed) return;

    NSValue *val = _pendingNotifyData[@(notifyId)];
    NSString *origUrl = url.length > 0 ? url : _pendingNotifyURLs[@(notifyId)];
    [_pendingNotifyData removeObjectForKey:@(notifyId)];
    [_pendingNotifyURLs removeObjectForKey:@(notifyId)];
    if (!val) return;

    NPPluginFuncs pf = inst.loader.pluginFuncs;
    if (pf.urlnotify) {
        pf.urlnotify(inst.npp, (origUrl ?: @"").UTF8String, reason, val.pointerValue);
    }
}

- (NPError)handleNPNGetURL:(NSString *)url
                    target:(nullable NSString *)target
                notifyData:(nullable void *)notifyData
                wantNotify:(BOOL)wantNotify {
    MFPluginInstance *inst = _instance;
    if (!inst || inst.destroyed) return NPERR_INVALID_INSTANCE_ERROR;

    // Intercept javascript: pseudo-URLs directly via NPRuntimeBridge
    if ([[url lowercaseString] hasPrefix:@"javascript:"]) {
        NSString *rawScript = [url substringFromIndex:11];
        NSString *decoded = [rawScript stringByRemovingPercentEncoding] ?: rawScript;
        [inst.runtimeBridge evaluateJavaScriptString:decoded result:NULL];
        if (wantNotify) {
            NPPluginFuncs pf = inst.loader.pluginFuncs;
            if (pf.urlnotify) {
                __weak MFPluginInstance *weakInst = inst;
                dispatch_async(dispatch_get_main_queue(), ^{
                    MFPluginInstance *s = weakInst;
                    if (s && !s.destroyed && s.loader.pluginFuncs.urlnotify) {
                        s.loader.pluginFuncs.urlnotify(s.npp, url.UTF8String, NPRES_DONE, notifyData);
                    }
                });
            }
        }
        return NPERR_NO_ERROR;
    }

    uint64_t notifyId = wantNotify ? [self registerNotifyData:notifyData url:url] : 0;
    [inst.transport sendType:MFMsgGetURL
                   requestId:0
                        json:@{
                            @"instanceId": inst.instanceId,
                            @"url": url ?: @"",
                            @"target": target ?: @"",
                            @"wantNotify": @(wantNotify),
                            @"notifyId": @(notifyId)
                        }
                      binary:nil];
    return NPERR_NO_ERROR;
}

- (NPError)handleNPNPostURL:(NSString *)url
                     target:(nullable NSString *)target
                       data:(NSData *)data
                     isFile:(BOOL)isFile
                 notifyData:(nullable void *)notifyData
                 wantNotify:(BOOL)wantNotify {
    MFPluginInstance *inst = _instance;
    if (!inst || inst.destroyed) return NPERR_INVALID_INSTANCE_ERROR;

    NSData *payload = data;
    if (isFile && data.length > 0) {
        NSString *path = [[NSString alloc] initWithData:data encoding:NSUTF8StringEncoding];
        if (path.length > 0) {
            NSData *fileData = [NSData dataWithContentsOfFile:path];
            if (fileData) payload = fileData;
        }
    }

    uint64_t notifyId = wantNotify ? [self registerNotifyData:notifyData url:url] : 0;
    [inst.transport sendType:MFMsgPostURL
                   requestId:0
                        json:@{
                            @"instanceId": inst.instanceId,
                            @"url": url ?: @"",
                            @"target": target ?: @"",
                            @"wantNotify": @(wantNotify),
                            @"notifyId": @(notifyId)
                        }
                      binary:payload];
    return NPERR_NO_ERROR;
}

- (void)handleIncomingMessage:(MFIPCMessage *)msg {
    MFPluginInstance *inst = _instance;
    if (!inst || inst.destroyed) return;
    NSDictionary *j = msg.json ?: @{};
    NPPluginFuncs pf = inst.loader.pluginFuncs;

    switch (msg.type) {
        case MFMsgStreamOpen: {
            NSString *sid = j[@"streamId"];
            if (!sid) return;

            MFActiveStream *st = [[MFActiveStream alloc] init];
            st.streamId = sid;
            st.url = j[@"url"] ?: @"";
            st.mimeType = j[@"mimeType"] ?: @"application/x-shockwave-flash";
            st.headers = j[@"headers"] ?: @"";
            st.stype = NP_NORMAL;
            st.wantNotify = [j[@"wantNotify"] boolValue];
            st.notifyId = [j[@"notifyId"] unsignedLongLongValue];
            if (st.wantNotify && st.notifyId > 0) {
                NSValue *v = _pendingNotifyData[@(st.notifyId)];
                if (v) st.notifyData = v.pointerValue;
            }
            st->_npStream.end = [j[@"totalLength"] unsignedIntValue];
            st->_npStream.lastmodified = [j[@"lastModified"] unsignedIntValue];
            [st prepareCStorage];

            uint16_t stype = NP_NORMAL;
            NPError err = NPERR_NO_ERROR;
            if (pf.newstream) {
                err = pf.newstream(inst.npp, (char *)st.mimeType.UTF8String, &st->_npStream, 0, &stype);
            }
            if (err != NPERR_NO_ERROR) {
                fprintf(stderr, "[Helper] NPP_NewStream(%s) failed: %d\n", st.url.UTF8String, err);
                if (st.wantNotify) {
                    [self deliverURLNotifyForId:st.notifyId url:st.url reason:NPRES_NETWORK_ERR];
                }
                return;
            }
            st.stype = stype;
            if (stype == NP_ASFILE || stype == NP_ASFILEONLY) {
                NSString *tmpPath = [NSTemporaryDirectory() stringByAppendingPathComponent:
                                     [NSString stringWithFormat:@"macflash_stream_%@.bin", sid]];
                [[NSFileManager defaultManager] createFileAtPath:tmpPath contents:nil attributes:nil];
                st.tempFilePath = tmpPath;
                st.tempFileHandle = [NSFileHandle fileHandleForWritingAtPath:tmpPath];
            }
            _streams[sid] = st;
            break;
        }
        case MFMsgStreamData: {
            NSString *sid = j[@"streamId"];
            MFActiveStream *st = sid ? _streams[sid] : nil;
            NSData *chunk = msg.binary;
            if (!st || st.closed || chunk.length == 0) return;

            if (st.tempFileHandle) {
                [st.tempFileHandle writeData:chunk];
            }
            if (st.stype != NP_ASFILEONLY && pf.write) {
                const uint8_t *bytes = (const uint8_t *)chunk.bytes;
                int32_t remaining = (int32_t)chunk.length;
                int32_t localPos = 0;
                while (remaining > 0 && !inst.destroyed && !st.closed) {
                    int32_t ready = pf.writeready ? pf.writeready(inst.npp, &st->_npStream) : remaining;
                    if (ready <= 0) ready = remaining;
                    int32_t toWrite = MIN(remaining, ready);
                    int32_t written = pf.write(inst.npp, &st->_npStream, st.offset, toWrite, (void *)(bytes + localPos));
                    if (written < 0) {
                        st.closed = YES;
                        break;
                    }
                    if (written == 0) break;
                    st.offset += written;
                    localPos += written;
                    remaining -= written;
                }
            } else {
                st.offset += (int32_t)chunk.length;
            }
            break;
        }
        case MFMsgStreamEnd: {
            NSString *sid = j[@"streamId"];
            MFActiveStream *st = sid ? _streams[sid] : nil;
            if (!st) return;
            NPReason reason = (NPReason)[j[@"reason"] intValue];

            if (st.tempFileHandle) {
                [st.tempFileHandle synchronizeFile];
                [st.tempFileHandle closeFile];
                st.tempFileHandle = nil;
                if (reason == NPRES_DONE && pf.asfile && st.tempFilePath) {
                    pf.asfile(inst.npp, &st->_npStream, st.tempFilePath.UTF8String);
                }
            }
            if (pf.destroystream) {
                pf.destroystream(inst.npp, &st->_npStream, reason);
            }
            if (st.wantNotify && st.notifyId > 0) {
                [self deliverURLNotifyForId:st.notifyId url:st.url reason:reason];
            }
            st.closed = YES;
            [_streams removeObjectForKey:sid];
            break;
        }
        case MFMsgURLNotify: {
            uint64_t nid = [j[@"notifyId"] unsignedLongLongValue];
            NSString *url = j[@"url"];
            NPReason reason = (NPReason)[j[@"reason"] intValue];
            [self deliverURLNotifyForId:nid url:url reason:reason];
            break;
        }
        default:
            break;
    }
}

- (void)cancelAllStreams {
    MFPluginInstance *inst = _instance;
    NPPluginFuncs pf = inst ? inst.loader.pluginFuncs : (NPPluginFuncs){0};
    for (MFActiveStream *st in _streams.allValues) {
        if (!st.closed && inst && !inst.destroyed && pf.destroystream) {
            pf.destroystream(inst.npp, &st->_npStream, NPRES_USER_BREAK);
        }
        st.closed = YES;
    }
    [_streams removeAllObjects];
    [_pendingNotifyData removeAllObjects];
    [_pendingNotifyURLs removeAllObjects];
}

@end
