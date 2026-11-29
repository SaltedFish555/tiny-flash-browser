#import "PluginLoader.h"
#import "PluginInstance.h"
#import "InputEventBridge.h"
#import "StreamManager.h"
#import "NPRuntimeBridge.h"
#include <dlfcn.h>

static MFPluginInstance *instanceFromNPP(NPP npp) {
    if (!npp || !npp->ndata) return nil;
    return (__bridge MFPluginInstance *)npp->ndata;
}

#pragma mark - NPNetscapeFuncs C Callbacks

static NPError mf_geturl(NPP instance, const char *url, const char *target) {
    MFPluginInstance *inst = instanceFromNPP(instance);
    if (!inst || !url) return NPERR_INVALID_PARAM;
    return [inst.streamManager handleNPNGetURL:[NSString stringWithUTF8String:url]
                                        target:target ? [NSString stringWithUTF8String:target] : nil
                                    notifyData:NULL
                                    wantNotify:NO];
}

static NPError mf_geturlnotify(NPP instance, const char *url, const char *target, void *notifyData) {
    MFPluginInstance *inst = instanceFromNPP(instance);
    if (!inst || !url) return NPERR_INVALID_PARAM;
    return [inst.streamManager handleNPNGetURL:[NSString stringWithUTF8String:url]
                                        target:target ? [NSString stringWithUTF8String:target] : nil
                                    notifyData:notifyData
                                    wantNotify:YES];
}

static NPError mf_posturl(NPP instance, const char *url, const char *target, uint32_t len, const char *buf, NPBool file) {
    MFPluginInstance *inst = instanceFromNPP(instance);
    if (!inst || !url) return NPERR_INVALID_PARAM;
    return [inst.streamManager handleNPNPostURL:[NSString stringWithUTF8String:url]
                                         target:target ? [NSString stringWithUTF8String:target] : nil
                                           data:(buf && len > 0) ? [NSData dataWithBytes:buf length:len] : [NSData data]
                                         isFile:(file != 0)
                                     notifyData:NULL
                                     wantNotify:NO];
}

static NPError mf_posturlnotify(NPP instance, const char *url, const char *target, uint32_t len, const char *buf, NPBool file, void *notifyData) {
    MFPluginInstance *inst = instanceFromNPP(instance);
    if (!inst || !url) return NPERR_INVALID_PARAM;
    return [inst.streamManager handleNPNPostURL:[NSString stringWithUTF8String:url]
                                         target:target ? [NSString stringWithUTF8String:target] : nil
                                           data:(buf && len > 0) ? [NSData dataWithBytes:buf length:len] : [NSData data]
                                         isFile:(file != 0)
                                     notifyData:notifyData
                                     wantNotify:YES];
}

static NPError mf_requestread(NPStream *stream, NPByteRange *rangeList) {
    return NPERR_STREAM_NOT_SEEKABLE;
}

static NPError mf_newstream(NPP instance, NPMIMEType type, const char *target, NPStream **stream) {
    return NPERR_GENERIC_ERROR;
}

static int32_t mf_write(NPP instance, NPStream *stream, int32_t len, void *buffer) {
    return 0;
}

static NPError mf_destroystream(NPP instance, NPStream *stream, NPReason reason) {
    return NPERR_NO_ERROR;
}

static void mf_status(NPP instance, const char *message) {
    // Optional status text notification
}

static const char *mf_uagent(NPP instance) {
    MFPluginInstance *inst = instanceFromNPP(instance);
    if (inst && inst.userAgent.length > 0) {
        return inst.userAgent.UTF8String;
    }
    return "Mozilla/5.0 (Macintosh; Intel Mac OS X 10_15_7) AppleWebKit/605.1.15 (KHTML, like Gecko) Version/13.1.2 Safari/605.1.15";
}

static void *mf_memalloc(uint32_t size) { return malloc(size > 0 ? size : 1); }
static void mf_memfree(void *ptr) { free(ptr); }
static uint32_t mf_memflush(uint32_t size) { return 0; }
static void mf_reloadplugins(NPBool reloadPages) {}
static void *mf_getJavaEnv(void) { return NULL; }
static void *mf_getJavaPeer(NPP instance) { return NULL; }

static NPError mf_getvalue(NPP instance, NPNVariable variable, void *value) {
    if (!value) return NPERR_INVALID_PARAM;
    MFPluginInstance *inst = instanceFromNPP(instance);
    static int dbg = -1;
    if (dbg < 0) dbg = (getenv("MACFLASH_DEBUG") != NULL);
    if (dbg) fprintf(stderr, "[Helper][DBG] NPN_GetValue(var=%d)\n", (int)variable);

    switch ((int)variable) {
        case NPNVjavascriptEnabledBool:
        case 11:
        case 4: // legacy alias safety
        case NPNVSupportsWindowless:
        case NPNVsupportsCoreGraphicsBool:
        case NPNVsupportsCocoaBool:
        case NPNVsupportsUpdatedCocoaTextInputBool:
            *(NPBool *)value = 1;
            return NPERR_NO_ERROR;

        case NPNVsupportsOpenGLBool:
        case NPNVsupportsCoreAnimationBool:
        case NPNVsupportsInvalidatingCoreAnimationBool:
            *(NPBool *)value = (inst && inst.useBitmapFallback) ? 0 : 1;
            return NPERR_NO_ERROR;

        case NPNVprivateModeBool:
        case NPNVisOfflineBool:
        case NPNVsupportsCarbonBool:
        case NPNVsupportsCompositingCoreAnimationBool:
            *(NPBool *)value = 0;
            return NPERR_NO_ERROR;

        case 23: // NPNVcontentsScaleFactor (double)
            *(double *)value = inst ? inst.scaleFactor : 1.0;
            return NPERR_NO_ERROR;

        case NPNVdocumentOrigin: {
            NSString *origin = @"null";
            if (inst && inst.pageURL.length > 0) {
                NSURL *u = [NSURL URLWithString:inst.pageURL];
                if (u.scheme.length > 0 && u.host.length > 0) {
                    origin = u.port ? [NSString stringWithFormat:@"%@://%@:%@", u.scheme, u.host, u.port]
                                    : [NSString stringWithFormat:@"%@://%@", u.scheme, u.host];
                } else if (u.scheme.length > 0) {
                    origin = [NSString stringWithFormat:@"%@://", u.scheme];
                }
            }
            NSData *d = [origin dataUsingEncoding:NSUTF8StringEncoding];
            char *buf = mf_memalloc((uint32_t)d.length + 1);
            if (d.length > 0) memcpy(buf, d.bytes, d.length);
            buf[d.length] = '\0';
            *(char **)value = buf;
            return NPERR_NO_ERROR;
        }

        case NPNVWindowNPObject:
            if (inst && inst.runtimeBridge) {
                *(NPObject **)value = [inst.runtimeBridge retainWindowObject];
                return NPERR_NO_ERROR;
            }
            return NPERR_GENERIC_ERROR;

        case NPNVPluginElementNPObject:
            if (inst && inst.runtimeBridge) {
                *(NPObject **)value = [inst.runtimeBridge retainPluginElementObject];
                return NPERR_NO_ERROR;
            }
            return NPERR_GENERIC_ERROR;

        default:
            return NPERR_GENERIC_ERROR;
    }
}

static NPError mf_setvalue(NPP instance, NPPVariable variable, void *value) {
    MFPluginInstance *inst = instanceFromNPP(instance);
    if (!inst) return NPERR_NO_ERROR;
    if (variable == NPPVpluginDrawingModel) {
        inst.drawingModel = (NPDrawingModel)(uintptr_t)value;
        return NPERR_NO_ERROR;
    }
    if (variable == NPPVpluginEventModel) {
        inst.eventModel = (NPEventModel)(uintptr_t)value;
        return NPERR_NO_ERROR;
    }
    if (variable == NPPVpluginTransparentBool) {
        inst.transparent = (value != NULL);
        return NPERR_NO_ERROR;
    }
    return NPERR_NO_ERROR;
}

static void mf_invalidaterect(NPP instance, NPRect *invalidRect) {
    MFPluginInstance *inst = instanceFromNPP(instance);
    if (inst) [inst handleInvalidateRect:invalidRect];
}

static void mf_invalidateregion(NPP instance, NPRegion invalidRegion) {
    MFPluginInstance *inst = instanceFromNPP(instance);
    if (inst) [inst handleInvalidateRect:NULL];
}

static void mf_forceredraw(NPP instance) {
    MFPluginInstance *inst = instanceFromNPP(instance);
    if (inst) [inst handleInvalidateRect:NULL];
}

static void mf_pushpopups(NPP npp, NPBool enabled) {}
static void mf_poppopups(NPP npp) {}

static void mf_asynccall(NPP instance, void (*func)(void *), void *userData) {
    if (!func) return;
    MFPluginInstance *inst = instanceFromNPP(instance);
    if (inst) {
        [inst scheduleAsyncCall:func userData:userData];
    } else {
        dispatch_async(dispatch_get_main_queue(), ^{ func(userData); });
    }
}

static NPError mf_getvalueforurl(NPP npp, NPNURLVariable variable, const char *url, char **value, uint32_t *len) {
    if (!value || !len) return NPERR_INVALID_PARAM;
    *value = NULL;
    *len = 0;
    if (variable != NPNURLVCookie || !url) return NPERR_GENERIC_ERROR;
    MFPluginInstance *inst = instanceFromNPP(npp);
    if (!inst || inst.destroyed || !inst.transport.isConnected) return NPERR_GENERIC_ERROR;

    MFPluginLoader *loader = inst.loader;
    MFIPCMessage *reply = [inst.transport sendSyncType:MFMsgGetCookiesForURL
                                                  json:@{
                                                      @"instanceId": inst.instanceId,
                                                      @"url": [NSString stringWithUTF8String:url] ?: @""
                                                  }
                                                binary:nil
                                             replyType:MFMsgGetCookiesForURLReply
                                               timeout:2.0
                                      reentrantHandler:^(MFIPCMessage *incoming) {
        [loader handleIncomingMessage:incoming];
    }];
    NSString *cookieStr = [reply.json[@"cookies"] isKindOfClass:[NSString class]] ? reply.json[@"cookies"] : @"";
    NSData *d = [cookieStr dataUsingEncoding:NSUTF8StringEncoding];
    char *buf = mf_memalloc((uint32_t)d.length + 1);
    if (d.length > 0) memcpy(buf, d.bytes, d.length);
    buf[d.length] = '\0';
    *value = buf;
    *len = (uint32_t)d.length;
    return NPERR_NO_ERROR;
}

static NPError mf_setvalueforurl(NPP npp, NPNURLVariable variable, const char *url, const char *value, uint32_t len) {
    return NPERR_NO_ERROR;
}

static NPError mf_getauthinfo(NPP npp, const char *protocol, const char *host, int32_t port,
                              const char *scheme, const char *realm,
                              char **username, uint32_t *ulen, char **password, uint32_t *plen) {
    return NPERR_GENERIC_ERROR;
}

static uint32_t mf_scheduletimer(NPP instance, uint32_t interval, NPBool repeat, void (*timerFunc)(NPP, uint32_t)) {
    MFPluginInstance *inst = instanceFromNPP(instance);
    if (!inst || !timerFunc) return 0;
    return [inst scheduleTimerWithIntervalMs:interval repeat:(repeat != 0) callback:timerFunc];
}

static void mf_unscheduletimer(NPP instance, uint32_t timerID) {
    MFPluginInstance *inst = instanceFromNPP(instance);
    if (inst) [inst unscheduleTimerWithId:timerID];
}

static NPError mf_popupcontextmenu(NPP instance, NPNSMenu *menu) {
    MFPluginInstance *inst = instanceFromNPP(instance);
    if (!inst || !menu) return NPERR_INVALID_PARAM;
    return [MFInputEventBridge handlePopUpContextMenu:menu forInstance:inst];
}

static NPBool mf_convertpoint(NPP instance, double sourceX, double sourceY, NPCoordinateSpace sourceSpace,
                              double *destX, double *destY, NPCoordinateSpace destSpace) {
    MFPluginInstance *inst = instanceFromNPP(instance);
    if (!inst) return false;
    return [inst convertPointX:sourceX y:sourceY fromSpace:sourceSpace destX:destX destY:destY toSpace:destSpace];
}

static NPBool mf_handleevent(NPP instance, void *event, NPBool handled) { return handled; }
static NPBool mf_unfocusinstance(NPP instance, uint32_t direction) { return true; }
static void mf_urlredirectresponse(NPP instance, void *notifyData, NPBool allow) {}
static NPError mf_initasyncsurface(NPP i, void *s, uint32_t f, void *d, void *sf) { return NPERR_GENERIC_ERROR; }
static NPError mf_finalizeasyncsurface(NPP i, void *sf) { return NPERR_GENERIC_ERROR; }
static void mf_setcurrentasyncsurface(NPP i, void *sf, NPRect *c) {}

#pragma mark - MFPluginLoader

@interface MFPluginLoader () {
    void *_dlHandle;
    NP_ShutdownFunc _fnShutdown;
    NSMutableDictionary<NSString *, MFPluginInstance *> *_instances;
}
@end

@implementation MFPluginLoader

+ (instancetype)sharedLoader {
    static MFPluginLoader *gLoader = nil;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{ gLoader = [[MFPluginLoader alloc] init]; });
    return gLoader;
}

- (instancetype)init {
    self = [super init];
    if (self) {
        _instances = [NSMutableDictionary dictionary];
    }
    return self;
}

- (NSString *)resolveMachOPathFrom:(NSString *)inputPath {
    NSFileManager *fm = [NSFileManager defaultManager];
    BOOL isDir = NO;
    if ([fm fileExistsAtPath:inputPath isDirectory:&isDir] && !isDir) {
        return inputPath;
    }
    NSString *inner = [inputPath stringByAppendingPathComponent:@"Contents/PlugIns/FlashPlayer-10.6.plugin/Contents/MacOS/FlashPlayer-10.6"];
    if ([fm fileExistsAtPath:inner]) return inner;
    NSString *outer = [inputPath stringByAppendingPathComponent:@"Contents/MacOS/Flash Player"];
    if ([fm fileExistsAtPath:outer]) return outer;
    return inputPath;
}

- (BOOL)loadPluginAtPath:(NSString *)pluginPath error:(NSError **)error {
    if (_loaded) return YES;

    NSString *binaryPath = [self resolveMachOPathFrom:pluginPath];
    _dlHandle = dlopen(binaryPath.UTF8String, RTLD_NOW | RTLD_LOCAL);
    if (!_dlHandle) {
        NSString *msg = [NSString stringWithFormat:@"dlopen(%@) failed: %s", binaryPath, dlerror() ?: "unknown"];
        if (error) *error = [NSError errorWithDomain:@"MacFlash" code:1 userInfo:@{NSLocalizedDescriptionKey: msg}];
        return NO;
    }

    NP_InitializeFunc fnInit = (NP_InitializeFunc)dlsym(_dlHandle, "NP_Initialize");
    NP_GetEntryPointsFunc fnGetEP = (NP_GetEntryPointsFunc)dlsym(_dlHandle, "NP_GetEntryPoints");
    _fnShutdown = (NP_ShutdownFunc)dlsym(_dlHandle, "NP_Shutdown");
    if (!fnInit || !fnGetEP) {
        NSString *msg = @"Missing NP_Initialize or NP_GetEntryPoints in plugin";
        if (error) *error = [NSError errorWithDomain:@"MacFlash" code:2 userInfo:@{NSLocalizedDescriptionKey: msg}];
        dlclose(_dlHandle);
        _dlHandle = NULL;
        return NO;
    }

    memset(&_browserFuncs, 0, sizeof(_browserFuncs));
    _browserFuncs.size = sizeof(_browserFuncs);
    _browserFuncs.version = (NP_VERSION_MAJOR << 8) | NP_VERSION_MINOR;
    _browserFuncs.geturl = mf_geturl;
    _browserFuncs.posturl = mf_posturl;
    _browserFuncs.requestread = mf_requestread;
    _browserFuncs.newstream = mf_newstream;
    _browserFuncs.write = mf_write;
    _browserFuncs.destroystream = mf_destroystream;
    _browserFuncs.status = mf_status;
    _browserFuncs.uagent = mf_uagent;
    _browserFuncs.memalloc = mf_memalloc;
    _browserFuncs.memfree = mf_memfree;
    _browserFuncs.memflush = mf_memflush;
    _browserFuncs.reloadplugins = mf_reloadplugins;
    _browserFuncs.getJavaEnv = mf_getJavaEnv;
    _browserFuncs.getJavaPeer = mf_getJavaPeer;
    _browserFuncs.geturlnotify = mf_geturlnotify;
    _browserFuncs.posturlnotify = mf_posturlnotify;
    _browserFuncs.getvalue = mf_getvalue;
    _browserFuncs.setvalue = mf_setvalue;
    _browserFuncs.invalidaterect = mf_invalidaterect;
    _browserFuncs.invalidateregion = mf_invalidateregion;
    _browserFuncs.forceredraw = mf_forceredraw;
    _browserFuncs.pushpopupsenabledstate = mf_pushpopups;
    _browserFuncs.poppopupsenabledstate = mf_poppopups;
    _browserFuncs.pluginthreadasynccall = mf_asynccall;
    _browserFuncs.getvalueforurl = mf_getvalueforurl;
    _browserFuncs.setvalueforurl = mf_setvalueforurl;
    _browserFuncs.getauthenticationinfo = mf_getauthinfo;
    _browserFuncs.scheduletimer = mf_scheduletimer;
    _browserFuncs.unscheduletimer = mf_unscheduletimer;
    _browserFuncs.popupcontextmenu = mf_popupcontextmenu;
    _browserFuncs.convertpoint = mf_convertpoint;
    _browserFuncs.handleevent = mf_handleevent;
    _browserFuncs.unfocusinstance = mf_unfocusinstance;
    _browserFuncs.urlredirectresponse = mf_urlredirectresponse;
    _browserFuncs.initasyncsurface = mf_initasyncsurface;
    _browserFuncs.finalizeasyncsurface = mf_finalizeasyncsurface;
    _browserFuncs.setcurrentasyncsurface = mf_setcurrentasyncsurface;

    [MFNPRuntimeBridge populateNetscapeFuncs:&_browserFuncs];

    memset(&_pluginFuncs, 0, sizeof(_pluginFuncs));
    _pluginFuncs.size = sizeof(_pluginFuncs);

    NPError e1 = fnInit(&_browserFuncs);
    NPError e2 = fnGetEP(&_pluginFuncs);
    if (e1 != NPERR_NO_ERROR || e2 != NPERR_NO_ERROR) {
        NSString *msg = [NSString stringWithFormat:@"NP_Initialize=%d NP_GetEntryPoints=%d", e1, e2];
        if (error) *error = [NSError errorWithDomain:@"MacFlash" code:3 userInfo:@{NSLocalizedDescriptionKey: msg}];
        dlclose(_dlHandle);
        _dlHandle = NULL;
        return NO;
    }

    _loaded = YES;
    fprintf(stderr, "[Helper] Loaded plugin: %s (pf.size=%u)\n", binaryPath.UTF8String, _pluginFuncs.size);
    return YES;
}

- (void)shutdown {
    [self destroyAllInstances];
    if (_loaded && _fnShutdown) {
        _fnShutdown();
    }
    _loaded = NO;
    if (_dlHandle) {
        dlclose(_dlHandle);
        _dlHandle = NULL;
    }
}

- (nullable MFPluginInstance *)instanceForId:(NSString *)instanceId {
    return instanceId ? _instances[instanceId] : nil;
}

- (nullable MFPluginInstance *)createInstanceWithId:(NSString *)instanceId
                                         parameters:(NSDictionary<NSString *, NSString *> *)params
                                            pageURL:(NSString *)pageURL
                                        envSnapshot:(nullable NSDictionary *)envSnapshot
                                              width:(double)width
                                             height:(double)height
                                        scaleFactor:(double)scaleFactor {
    if (!instanceId || !_loaded) return nil;
    if (_instances[instanceId]) {
        [self destroyInstanceWithId:instanceId];
    }

    MFPluginInstance *inst = [[MFPluginInstance alloc] initWithInstanceId:instanceId
                                                                   loader:self
                                                                transport:self.transport];
    _instances[instanceId] = inst;
    if (![inst startWithParameters:params pageURL:pageURL envSnapshot:envSnapshot width:width height:height scaleFactor:scaleFactor]) {
        [_instances removeObjectForKey:instanceId];
        return nil;
    }
    return inst;
}

- (void)destroyInstanceWithId:(NSString *)instanceId {
    MFPluginInstance *inst = _instances[instanceId];
    if (!inst) return;
    [inst destroy];
    [_instances removeObjectForKey:instanceId];
}

- (void)destroyAllInstances {
    NSArray<NSString *> *keys = [_instances.allKeys copy];
    for (NSString *k in keys) {
        [self destroyInstanceWithId:k];
    }
}

- (void)handleIncomingMessage:(MFIPCMessage *)msg {
    NSDictionary *j = msg.json ?: @{};
    NSString *instId = j[@"instanceId"];

    switch (msg.type) {
        case MFMsgCreateInstance: {
            NSDictionary *params = j[@"params"] ?: @{};
            NSString *pageURL = j[@"pageURL"] ?: @"";
            NSDictionary *env = j[@"env"];
            double w = [j[@"width"] doubleValue];
            double h = [j[@"height"] doubleValue];
            double scale = [j[@"scaleFactor"] doubleValue];
            if (scale <= 0) scale = 2.0;

            MFPluginInstance *inst = [self createInstanceWithId:instId
                                                     parameters:params
                                                        pageURL:pageURL
                                                    envSnapshot:env
                                                          width:w
                                                         height:h
                                                    scaleFactor:scale];
            [self.transport sendType:MFMsgInstanceReady
                           requestId:msg.requestId
                                json:@{
                                    @"instanceId": instId ?: @"",
                                    @"ok": @(inst != nil),
                                    @"contextId": @(inst ? inst.contextId : 0),
                                    @"renderMode": inst ? inst.renderMode : @"none",
                                    @"drawingModel": @(inst ? inst.drawingModel : 0),
                                    @"eventModel": @(inst ? inst.eventModel : 0)
                                }
                              binary:nil];
            break;
        }
        case MFMsgDestroyInstance: {
            [self destroyInstanceWithId:instId];
            break;
        }
        case MFMsgSetGeometry: {
            MFPluginInstance *inst = [self instanceForId:instId];
            [inst updateGeometryWithJSON:j];
            break;
        }
        case MFMsgEnvSnapshot: {
            MFPluginInstance *inst = [self instanceForId:instId];
            if (inst) {
                [inst updateEnvSnapshot:j[@"env"] ?: @{}];
            } else {
                for (MFPluginInstance *allInst in _instances.allValues) {
                    [allInst updateEnvSnapshot:j[@"env"] ?: @{}];
                }
            }
            break;
        }
        case MFMsgMouseEvent:
        case MFMsgWheelEvent:
        case MFMsgKeyEvent:
        case MFMsgFocusEvent:
        case MFMsgTextInputEvent: {
            MFPluginInstance *inst = [self instanceForId:instId];
            if (inst) [MFInputEventBridge dispatchMessage:msg toInstance:inst];
            break;
        }
        case MFMsgStreamOpen:
        case MFMsgStreamData:
        case MFMsgStreamEnd:
        case MFMsgURLNotify: {
            MFPluginInstance *inst = [self instanceForId:instId];
            if (inst) [inst.streamManager handleIncomingMessage:msg];
            break;
        }
        case MFMsgFlashInvoke: {
            MFPluginInstance *inst = [self instanceForId:instId];
            if (inst && inst.runtimeBridge) {
                [inst.runtimeBridge handleFlashInvokeMessage:msg];
            } else {
                [self.transport sendType:MFMsgFlashInvokeReply
                               requestId:msg.requestId
                                    json:@{@"ok": @NO, @"error": @"Instance not found"}
                                  binary:nil];
            }
            break;
        }
        case MFMsgFlashHasMember: {
            MFPluginInstance *inst = [self instanceForId:instId];
            if (inst && inst.runtimeBridge) {
                [inst.runtimeBridge handleFlashHasMemberMessage:msg];
            } else {
                [self.transport sendType:MFMsgFlashHasMemberReply
                               requestId:msg.requestId
                                    json:@{@"has": @NO}
                                  binary:nil];
            }
            break;
        }
        default:
            break;
    }
}

@end
