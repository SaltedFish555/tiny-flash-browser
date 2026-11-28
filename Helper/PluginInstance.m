#import "PluginInstance.h"
#import "PluginLoader.h"
#import "StreamManager.h"
#import "NPRuntimeBridge.h"

@interface CAContext : NSObject
+ (CAContext *)remoteContextWithOptions:(NSDictionary *)options;
@property (readonly) uint32_t contextId;
@property (retain) CALayer *layer;
- (void)invalidate;
@end

@interface MFTimerBox : NSObject
@property (nonatomic, assign) uint32_t timerId;
@property (nonatomic, assign) BOOL repeat;
@property (nonatomic, assign) void (*callback)(NPP, uint32_t);
@property (nonatomic, strong) NSTimer *timer;
@end
@implementation MFTimerBox
@end

@interface MFPluginInstance () {
    NPP_t _nppStorage;
    NPWindow _npWindow;
    CAContext *_caContext;
    CALayer *_rootLayer;
    CALayer *_pluginLayer;
    NSMutableDictionary<NSNumber *, MFTimerBox *> *_timers;
    uint32_t _nextTimerId;
    BOOL _flushPending;
    BOOL _useBitmapFallback;
}
@end

@implementation MFPluginInstance

- (instancetype)initWithInstanceId:(NSString *)instanceId
                            loader:(MFPluginLoader *)loader
                         transport:(MFIPCTransport *)transport {
    self = [super init];
    if (self) {
        _instanceId = [instanceId copy];
        _loader = loader;
        _transport = transport;
        _timers = [NSMutableDictionary dictionary];
        _nextTimerId = 1;
        _scaleFactor = 2.0;
        _envSnapshot = @{};
        _drawingModel = NPDrawingModelInvalidatingCoreAnimation;
        _eventModel = NPEventModelCocoa;
        _streamManager = [[MFStreamManager alloc] initWithInstance:self];
        _runtimeBridge = [[MFNPRuntimeBridge alloc] initWithInstance:self];

        const char *modeEnv = getenv("MACFLASH_RENDER_MODE");
        _useBitmapFallback = (modeEnv && strcmp(modeEnv, "bitmap") == 0);
        _renderMode = _useBitmapFallback ? @"bitmap" : @"calayerhost";
    }
    return self;
}

- (NPP)npp {
    return &_nppStorage;
}

- (BOOL)startWithParameters:(NSDictionary<NSString *, NSString *> *)params
                    pageURL:(NSString *)pageURL
                envSnapshot:(nullable NSDictionary *)envSnapshot
                      width:(double)width
                     height:(double)height
                scaleFactor:(double)scaleFactor {
    _pageURL = [pageURL copy] ?: @"";
    _scaleFactor = scaleFactor > 0 ? scaleFactor : 2.0;
    _width = width > 0 ? width : 300;
    _height = height > 0 ? height : 200;
    if (envSnapshot) {
        [self updateEnvSnapshot:envSnapshot];
    }

    memset(&_nppStorage, 0, sizeof(_nppStorage));
    _nppStorage.ndata = (__bridge void *)self;

    // Build NPAPI argn/argv arrays, ensuring sensible defaults for Flash Player
    NSMutableDictionary<NSString *, NSString *> *merged = [params mutableCopy] ?: [NSMutableDictionary dictionary];
    if (!merged[@"type"]) merged[@"type"] = @"application/x-shockwave-flash";
    if (!merged[@"wmode"]) merged[@"wmode"] = @"direct";
    if (!merged[@"allowscriptaccess"] && !merged[@"allowScriptAccess"]) {
        merged[@"allowScriptAccess"] = @"always";
    }

    NSUInteger count = merged.count;
    char **argn = calloc(count + 1, sizeof(char *));
    char **argv = calloc(count + 1, sizeof(char *));
    NSUInteger idx = 0;
    for (NSString *k in merged) {
        NSString *v = [merged[k] description] ?: @"";
        argn[idx] = strdup(k.UTF8String);
        argv[idx] = strdup(v.UTF8String);
        idx++;
    }

    NPPluginFuncs pf = self.loader.pluginFuncs;
    NPError err = pf.newp((char *)"application/x-shockwave-flash", &_nppStorage, NP_EMBED, (int16_t)count, argn, argv, NULL);

    for (NSUInteger i = 0; i < count; i++) {
        free(argn[i]);
        free(argv[i]);
    }
    free(argn);
    free(argv);

    if (err != NPERR_NO_ERROR) {
        fprintf(stderr, "[Helper] NPP_New failed for %s: %d\n", _instanceId.UTF8String, err);
        return NO;
    }

    // Retrieve CoreAnimation layer from Flash Player
    void *rawLayer = NULL;
    if (pf.getvalue && (_drawingModel == NPDrawingModelCoreAnimation || _drawingModel == NPDrawingModelInvalidatingCoreAnimation)) {
        NPError gErr = pf.getvalue(&_nppStorage, NPPVpluginCoreAnimationLayer, &rawLayer);
        if (gErr == NPERR_NO_ERROR && rawLayer) {
            _pluginLayer = (__bridge CALayer *)rawLayer;
        }
    }

    // Setup remote CAContext for zero-copy CALayerHost compositing
    _rootLayer = [CALayer layer];
    _rootLayer.anchorPoint = CGPointMake(0, 0);
    _rootLayer.position = CGPointMake(0, 0);
    _rootLayer.bounds = CGRectMake(0, 0, _width, _height);
    _rootLayer.contentsScale = _scaleFactor;
    _rootLayer.masksToBounds = YES;

    if (_pluginLayer) {
        _pluginLayer.anchorPoint = CGPointMake(0, 0);
        _pluginLayer.position = CGPointMake(0, 0);
        _pluginLayer.bounds = CGRectMake(0, 0, _width, _height);
        _pluginLayer.contentsScale = _scaleFactor;
        [_rootLayer addSublayer:_pluginLayer];
    }

    Class caCtxClass = NSClassFromString(@"CAContext");
    if (caCtxClass) {
        _caContext = [caCtxClass remoteContextWithOptions:@{}];
        if (_caContext) {
            _caContext.layer = _rootLayer;
            _contextId = _caContext.contextId;
        }
    }

    [self applyNPWindowWidth:_width height:_height clipTop:0 clipLeft:0 clipBottom:_height clipRight:_width];
    [CATransaction flush];

    fprintf(stderr, "[Helper] Instance %s ready: contextId=%u drawing=%d event=%d layer=%p\n",
            _instanceId.UTF8String, _contextId, _drawingModel, _eventModel, (__bridge void *)_pluginLayer);
    return YES;
}

- (void)applyNPWindowWidth:(double)w height:(double)h
                   clipTop:(double)ct clipLeft:(double)cl clipBottom:(double)cb clipRight:(double)cr {
    if (_destroyed) return;
    _width = MAX(1.0, w);
    _height = MAX(1.0, h);

    [CATransaction begin];
    [CATransaction setDisableActions:YES];
    _rootLayer.bounds = CGRectMake(0, 0, _width, _height);
    _rootLayer.contentsScale = _scaleFactor;
    if (_pluginLayer) {
        _pluginLayer.bounds = CGRectMake(0, 0, _width, _height);
        _pluginLayer.position = CGPointMake(0, 0);
        _pluginLayer.contentsScale = _scaleFactor;
        for (CALayer *sub in _pluginLayer.sublayers) {
            sub.contentsScale = _scaleFactor;
        }
    }
    [CATransaction commit];

    memset(&_npWindow, 0, sizeof(_npWindow));
    _npWindow.window = NULL;
    _npWindow.x = 0;
    _npWindow.y = 0;
    _npWindow.width = (uint32_t)llround(_width);
    _npWindow.height = (uint32_t)llround(_height);
    _npWindow.clipRect.top = (uint16_t)MAX(0, MIN(65535, llround(ct)));
    _npWindow.clipRect.left = (uint16_t)MAX(0, MIN(65535, llround(cl)));
    _npWindow.clipRect.bottom = (uint16_t)MAX(0, MIN(65535, llround(cb)));
    _npWindow.clipRect.right = (uint16_t)MAX(0, MIN(65535, llround(cr)));
    _npWindow.type = NPWindowTypeDrawable;

    NPPluginFuncs pf = self.loader.pluginFuncs;
    if (pf.setwindow) {
        pf.setwindow(&_nppStorage, &_npWindow);
    }
}

- (void)updateGeometryWithJSON:(NSDictionary *)json {
    if (_destroyed) return;
    double w = [json[@"width"] doubleValue];
    double h = [json[@"height"] doubleValue];
    double scale = [json[@"scaleFactor"] doubleValue];
    if (scale > 0) _scaleFactor = scale;
    if (json[@"windowOriginX"]) _windowOriginX = [json[@"windowOriginX"] doubleValue];
    if (json[@"windowOriginY"]) _windowOriginY = [json[@"windowOriginY"] doubleValue];
    if (json[@"screenOriginX"]) _screenOriginX = [json[@"screenOriginX"] doubleValue];
    if (json[@"screenOriginY"]) _screenOriginY = [json[@"screenOriginY"] doubleValue];

    double ct = json[@"clipTop"] ? [json[@"clipTop"] doubleValue] : 0;
    double cl = json[@"clipLeft"] ? [json[@"clipLeft"] doubleValue] : 0;
    double cb = json[@"clipBottom"] ? [json[@"clipBottom"] doubleValue] : h;
    double cr = json[@"clipRight"] ? [json[@"clipRight"] doubleValue] : w;

    [self applyNPWindowWidth:w height:h clipTop:ct clipLeft:cl clipBottom:cb clipRight:cr];
    [self handleInvalidateRect:NULL];
}

- (void)updateEnvSnapshot:(NSDictionary *)env {
    if (!env) return;
    _envSnapshot = [env copy];
    if ([env[@"userAgent"] isKindOfClass:[NSString class]]) {
        _userAgent = env[@"userAgent"];
    }
    if ([env[@"href"] isKindOfClass:[NSString class]] && ((NSString *)env[@"href"]).length > 0) {
        _pageURL = env[@"href"];
    }
}

- (void)markLayerTreeNeedsDisplay:(CALayer *)layer {
    if (!layer) return;
    [layer setNeedsDisplay];
    for (CALayer *sub in layer.sublayers) {
        [self markLayerTreeNeedsDisplay:sub];
    }
}

- (void)handleInvalidateRect:(nullable NPRect *)invalidRect {
    if (_destroyed) return;
    _invalidateCount++;
    [self markLayerTreeNeedsDisplay:_pluginLayer];

    if (!_flushPending) {
        _flushPending = YES;
        __weak typeof(self) weakSelf = self;
        dispatch_async(dispatch_get_main_queue(), ^{
            __strong typeof(weakSelf) s = weakSelf;
            if (!s || s->_destroyed) return;
            s->_flushPending = NO;
            [CATransaction flush];
            if (s->_useBitmapFallback) {
                [s sendBitmapFallbackFrame];
            }
        });
    }
}

- (void)sendBitmapFallbackFrame {
    if (_width < 1 || _height < 1) return;
    int pw = (int)llround(_width * _scaleFactor);
    int ph = (int)llround(_height * _scaleFactor);
    if (pw <= 0 || ph <= 0 || pw > 4096 || ph > 4096) return;

    size_t bytesPerRow = (size_t)pw * 4;
    NSMutableData *pixels = [NSMutableData dataWithLength:bytesPerRow * (size_t)ph];
    CGColorSpaceRef cs = CGColorSpaceCreateDeviceRGB();
    CGContextRef ctx = CGBitmapContextCreate(pixels.mutableBytes, pw, ph, 8, bytesPerRow, cs,
                                             kCGImageAlphaPremultipliedFirst | kCGBitmapByteOrder32Little);
    CGColorSpaceRelease(cs);
    if (!ctx) return;

    // Cocoa DrawRect expects top-left flipped coordinate space matching pluginX/pluginY
    CGContextTranslateCTM(ctx, 0, ph);
    CGContextScaleCTM(ctx, _scaleFactor, -_scaleFactor);

    NPPluginFuncs pf = self.loader.pluginFuncs;
    if (_drawingModel == NPDrawingModelCoreGraphics && pf.event) {
        NPCocoaEvent drawEv;
        memset(&drawEv, 0, sizeof(drawEv));
        drawEv.type = NPCocoaEventDrawRect;
        drawEv.version = 0;
        drawEv.data.draw.context = ctx;
        drawEv.data.draw.x = 0;
        drawEv.data.draw.y = 0;
        drawEv.data.draw.width = _width;
        drawEv.data.draw.height = _height;
        pf.event(&_nppStorage, &drawEv);
    } else if (_rootLayer) {
        [_rootLayer renderInContext:ctx];
    }
    CGContextRelease(ctx);

    [self.transport sendType:MFMsgFrameReady
                   requestId:0
                        json:@{
                            @"instanceId": _instanceId,
                            @"pixelWidth": @(pw),
                            @"pixelHeight": @(ph),
                            @"bytesPerRow": @(bytesPerRow)
                        }
                      binary:pixels];
}

- (uint32_t)scheduleTimerWithIntervalMs:(uint32_t)intervalMs repeat:(BOOL)repeat callback:(void (*)(NPP, uint32_t))callback {
    if (_destroyed || !callback) return 0;
    uint32_t tid = _nextTimerId++;
    MFTimerBox *box = [[MFTimerBox alloc] init];
    box.timerId = tid;
    box.repeat = repeat;
    box.callback = callback;

    NSTimeInterval sec = MAX(0.001, (double)intervalMs / 1000.0);
    __weak typeof(self) weakSelf = self;
    box.timer = [NSTimer scheduledTimerWithTimeInterval:sec repeats:repeat block:^(NSTimer * _Nonnull t) {
        __strong typeof(weakSelf) s = weakSelf;
        if (!s || s->_destroyed) {
            [t invalidate];
            return;
        }
        MFTimerBox *active = s->_timers[@(tid)];
        if (!active) {
            [t invalidate];
            return;
        }
        if (!active.repeat) {
            [s->_timers removeObjectForKey:@(tid)];
        }
        active.callback(&s->_nppStorage, tid);
    }];
    [[NSRunLoop mainRunLoop] addTimer:box.timer forMode:NSRunLoopCommonModes];
    _timers[@(tid)] = box;
    return tid;
}

- (void)unscheduleTimerWithId:(uint32_t)timerId {
    MFTimerBox *box = _timers[@(timerId)];
    if (!box) return;
    [box.timer invalidate];
    [_timers removeObjectForKey:@(timerId)];
}

- (void)scheduleAsyncCall:(void (*)(void *))func userData:(void *)userData {
    __weak typeof(self) weakSelf = self;
    dispatch_async(dispatch_get_main_queue(), ^{
        __strong typeof(weakSelf) s = weakSelf;
        if (!s || s->_destroyed) return;
        func(userData);
    });
}

- (NPBool)convertPointX:(double)sourceX y:(double)sourceY fromSpace:(NPCoordinateSpace)sourceSpace
                  destX:(double *)destX destY:(double *)destY toSpace:(NPCoordinateSpace)destSpace {
    // Convert source into flipped-screen coordinates first (origin top-left of primary screen)
    double fsx = sourceX, fsy = sourceY;
    double screenH = [NSScreen mainScreen].frame.size.height;

    switch (sourceSpace) {
        case NPCoordinateSpacePlugin:
            fsx = _screenOriginX + sourceX;
            fsy = _screenOriginY + sourceY;
            break;
        case NPCoordinateSpaceFlippedWindow:
            fsx = (_screenOriginX - _windowOriginX) + sourceX;
            fsy = (_screenOriginY - _windowOriginY) + sourceY;
            break;
        case NPCoordinateSpaceWindow:
            fsx = (_screenOriginX - _windowOriginX) + sourceX;
            fsy = (_screenOriginY - _windowOriginY) + (_height - sourceY);
            break;
        case NPCoordinateSpaceScreen:
            fsy = screenH - sourceY;
            break;
        case NPCoordinateSpaceFlippedScreen:
            break;
        default:
            return false;
    }

    double ox = fsx, oy = fsy;
    switch (destSpace) {
        case NPCoordinateSpacePlugin:
            ox = fsx - _screenOriginX;
            oy = fsy - _screenOriginY;
            break;
        case NPCoordinateSpaceFlippedWindow:
            ox = fsx - (_screenOriginX - _windowOriginX);
            oy = fsy - (_screenOriginY - _windowOriginY);
            break;
        case NPCoordinateSpaceWindow:
            ox = fsx - (_screenOriginX - _windowOriginX);
            oy = _height - (fsy - (_screenOriginY - _windowOriginY));
            break;
        case NPCoordinateSpaceScreen:
            oy = screenH - fsy;
            break;
        case NPCoordinateSpaceFlippedScreen:
            break;
        default:
            return false;
    }

    if (destX) *destX = ox;
    if (destY) *destY = oy;
    return true;
}

- (void)destroy {
    if (_destroyed) return;
    _destroyed = YES;

    for (MFTimerBox *box in _timers.allValues) {
        [box.timer invalidate];
    }
    [_timers removeAllObjects];
    [_streamManager cancelAllStreams];
    [_runtimeBridge invalidate];

    NPPluginFuncs pf = self.loader.pluginFuncs;
    if (pf.destroy && _nppStorage.pdata) {
        NPSavedData *saved = NULL;
        pf.destroy(&_nppStorage, &saved);
    }
    _nppStorage.pdata = NULL;
    _nppStorage.ndata = NULL;

    [_pluginLayer removeFromSuperlayer];
    _pluginLayer = nil;
    _rootLayer = nil;
    if (_caContext) {
        [_caContext invalidate];
        _caContext = nil;
    }
    _contextId = 0;
}

@end
