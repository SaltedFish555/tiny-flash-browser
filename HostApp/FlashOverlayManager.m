#import "FlashOverlayManager.h"
#import "../Shared/IPCProtocol.h"

@interface CALayerHost : CALayer
@property (nonatomic) uint32_t contextId;
@property (nonatomic) BOOL preservesFlip;
@end

@implementation MFFlashOverlayRootView

- (BOOL)isFlipped { return YES; }

- (NSView *)hitTest:(NSPoint)point {
    if (self.isHidden || !NSPointInRect(point, self.frame)) return nil;
    // Only intercept events inside actual Flash plugin subviews; pass through everything else to WKWebView
    NSPoint local = [self convertPoint:point fromView:self.superview];
    for (NSView *sub in [self.subviews reverseObjectEnumerator]) {
        if (sub.isHidden) continue;
        if (NSPointInRect(local, sub.frame)) {
            NSView *hit = [sub hitTest:local];
            if (hit) return hit;
        }
    }
    return nil;
}

@end

@interface MFFlashPluginView : NSView {
    NSTrackingArea *_trackingArea;
    CALayerHost *_layerHost;
    CALayer *_bitmapLayer;
    BOOL _useBitmap;
    CGPoint _contentOffset; // offset of visible clipped rect relative to full plugin top-left
    CGSize _fullPluginSize;
    CFTimeInterval _lastMoveSentTime;
}
@property (nonatomic, copy) NSString *instanceId;
@property (nonatomic, weak) MFIPCTransport *transport;
- (instancetype)initWithInstanceId:(NSString *)instanceId
                         transport:(MFIPCTransport *)transport
                         contextId:(uint32_t)contextId
                        renderMode:(NSString *)renderMode;
- (void)applyGeometry:(NSDictionary *)geom;
- (void)updateBitmapPixels:(NSData *)pixels width:(int)pw height:(int)ph bytesPerRow:(size_t)bpr;
@end

@implementation MFFlashPluginView

- (instancetype)initWithInstanceId:(NSString *)instanceId
                         transport:(MFIPCTransport *)transport
                         contextId:(uint32_t)contextId
                        renderMode:(NSString *)renderMode {
    self = [super initWithFrame:NSMakeRect(0, 0, 1, 1)];
    if (self) {
        _instanceId = [instanceId copy];
        _transport = transport;
        _useBitmap = [renderMode isEqualToString:@"bitmap"];

        CALayer *backing = [CALayer layer];
        backing.geometryFlipped = YES;
        backing.masksToBounds = YES;
        backing.backgroundColor = [NSColor clearColor].CGColor;
        self.layer = backing;
        self.wantsLayer = YES;

        if (!_useBitmap && contextId != 0) {
            Class hostClass = NSClassFromString(@"CALayerHost");
            if (hostClass) {
                _layerHost = [[hostClass alloc] init];
                _layerHost.contextId = contextId;
                _layerHost.preservesFlip = YES;
                _layerHost.anchorPoint = CGPointMake(0, 0);
                _layerHost.position = CGPointMake(0, 0);
                [backing addSublayer:_layerHost];
            }
        }
        if (!_layerHost) {
            _useBitmap = YES;
            _bitmapLayer = [CALayer layer];
            _bitmapLayer.anchorPoint = CGPointMake(0, 0);
            _bitmapLayer.position = CGPointMake(0, 0);
            [backing addSublayer:_bitmapLayer];
        }
    }
    return self;
}

- (BOOL)isFlipped { return YES; }
- (BOOL)acceptsFirstResponder { return YES; }
- (BOOL)acceptsFirstMouse:(NSEvent *)event { return YES; }

- (void)dealloc {
    [[NSNotificationCenter defaultCenter] removeObserver:self];
}

- (void)viewDidMoveToWindow {
    [super viewDidMoveToWindow];
    [[NSNotificationCenter defaultCenter] removeObserver:self name:NSWindowDidBecomeKeyNotification object:nil];
    [[NSNotificationCenter defaultCenter] removeObserver:self name:NSWindowDidResignKeyNotification object:nil];
    if (self.window) {
        [[NSNotificationCenter defaultCenter] addObserver:self
                                                 selector:@selector(onWindowKeyChanged:)
                                                     name:NSWindowDidBecomeKeyNotification
                                                   object:self.window];
        [[NSNotificationCenter defaultCenter] addObserver:self
                                                 selector:@selector(onWindowKeyChanged:)
                                                     name:NSWindowDidResignKeyNotification
                                                   object:self.window];
        [self sendWindowFocus:self.window.isKeyWindow];
    }
}

- (void)onWindowKeyChanged:(NSNotification *)note {
    [self sendWindowFocus:[note.name isEqualToString:NSWindowDidBecomeKeyNotification]];
}

- (void)sendWindowFocus:(BOOL)focused {
    [_transport sendType:MFMsgFocusEvent requestId:0 json:@{
        @"instanceId": _instanceId, @"window": @YES, @"focused": @(focused)
    } binary:nil];
}

- (void)updateTrackingAreas {
    [super updateTrackingAreas];
    if (_trackingArea) [self removeTrackingArea:_trackingArea];
    NSTrackingAreaOptions opts = NSTrackingMouseEnteredAndExited | NSTrackingMouseMoved |
                                 NSTrackingActiveInKeyWindow | NSTrackingInVisibleRect;
    _trackingArea = [[NSTrackingArea alloc] initWithRect:self.bounds options:opts owner:self userInfo:nil];
    [self addTrackingArea:_trackingArea];
}

- (void)applyGeometry:(NSDictionary *)geom {
    double x = [geom[@"x"] doubleValue];
    double y = [geom[@"y"] doubleValue];
    double w = [geom[@"width"] doubleValue];
    double h = [geom[@"height"] doubleValue];
    double vx = geom[@"visX"] ? [geom[@"visX"] doubleValue] : x;
    double vy = geom[@"visY"] ? [geom[@"visY"] doubleValue] : y;
    double vw = geom[@"visWidth"] ? [geom[@"visWidth"] doubleValue] : w;
    double vh = geom[@"visHeight"] ? [geom[@"visHeight"] doubleValue] : h;
    BOOL visible = geom[@"visible"] ? [geom[@"visible"] boolValue] : (vw > 0 && vh > 0);
    double dpr = [geom[@"dpr"] doubleValue];
    if (dpr <= 0) dpr = self.window.backingScaleFactor ?: 2.0;

    _fullPluginSize = CGSizeMake(MAX(1, w), MAX(1, h));
    _contentOffset = CGPointMake(vx - x, vy - y);

    self.hidden = !visible;
    self.frame = NSMakeRect(vx, vy, MAX(0, vw), MAX(0, vh));
    if (getenv("MACFLASH_DEBUG")) {
        fprintf(stderr, "[Host][GEOM] %s vis=%d frame=(%.0f,%.0f %.0fx%.0f) full=(%.0fx%.0f) superFrame=%s superHidden=%d masks=%d z=%.0f\n",
                _instanceId.UTF8String, (int)visible, vx, vy, vw, vh, w, h,
                NSStringFromRect(self.superview.frame).UTF8String,
                (int)self.superview.isHidden,
                (int)self.superview.layer.masksToBounds,
                self.superview.layer.zPosition);
    }

    [CATransaction begin];
    [CATransaction setDisableActions:YES];
    CALayer *contentLayer = _layerHost ?: _bitmapLayer;
    contentLayer.bounds = CGRectMake(0, 0, _fullPluginSize.width, _fullPluginSize.height);
    contentLayer.position = CGPointMake(-_contentOffset.x, -_contentOffset.y);
    contentLayer.contentsScale = dpr;
    [CATransaction commit];

    // Compute screen & window origins for Helper NPN_ConvertPoint
    NSPoint winOrigin = [self convertPoint:NSMakePoint(-_contentOffset.x, -_contentOffset.y) toView:nil];
    NSPoint screenOrigin = self.window ? [self.window convertPointToScreen:winOrigin] : NSZeroPoint;
    double screenH = [NSScreen mainScreen].frame.size.height;

    [_transport sendType:MFMsgSetGeometry requestId:0 json:@{
        @"instanceId": _instanceId,
        @"width": @(_fullPluginSize.width),
        @"height": @(_fullPluginSize.height),
        @"scaleFactor": @(dpr),
        @"visible": @(visible),
        @"clipLeft": @(MAX(0, _contentOffset.x)),
        @"clipTop": @(MAX(0, _contentOffset.y)),
        @"clipRight": @(MIN(_fullPluginSize.width, _contentOffset.x + vw)),
        @"clipBottom": @(MIN(_fullPluginSize.height, _contentOffset.y + vh)),
        @"windowOriginX": @(winOrigin.x),
        @"windowOriginY": @(self.window ? (self.window.contentView.bounds.size.height - winOrigin.y) : 0),
        @"screenOriginX": @(screenOrigin.x),
        @"screenOriginY": @(screenH - screenOrigin.y)
    } binary:nil];
}

- (void)updateBitmapPixels:(NSData *)pixels width:(int)pw height:(int)ph bytesPerRow:(size_t)bpr {
    if (!_bitmapLayer || pixels.length == 0 || pw <= 0 || ph <= 0) return;
    CGDataProviderRef prov = CGDataProviderCreateWithCFData((__bridge CFDataRef)pixels);
    CGColorSpaceRef cs = CGColorSpaceCreateDeviceRGB();
    CGImageRef img = CGImageCreate((size_t)pw, (size_t)ph, 8, 32, bpr, cs,
                                   kCGImageAlphaPremultipliedFirst | kCGBitmapByteOrder32Little,
                                   prov, NULL, false, kCGRenderingIntentDefault);
    CGColorSpaceRelease(cs);
    CGDataProviderRelease(prov);
    if (img) {
        [CATransaction begin];
        [CATransaction setDisableActions:YES];
        _bitmapLayer.contents = (__bridge id)img;
        [CATransaction commit];
        CGImageRelease(img);
    }
}

#pragma mark - Event Forwarding to Helper

- (NSPoint)pluginPointForEvent:(NSEvent *)event {
    NSPoint p = [self convertPoint:event.locationInWindow fromView:nil];
    return NSMakePoint(p.x + _contentOffset.x, p.y + _contentOffset.y);
}

- (void)sendMouseKind:(NSString *)kind event:(NSEvent *)event button:(int)button {
    NSPoint p = [self pluginPointForEvent:event];
    [_transport sendType:MFMsgMouseEvent requestId:0 json:@{
        @"instanceId": _instanceId,
        @"kind": kind,
        @"x": @(p.x),
        @"y": @(p.y),
        @"button": @(button),
        @"clickCount": @(event.clickCount),
        @"modifiers": @((uint32_t)event.modifierFlags)
    } binary:nil];
}

- (void)mouseDown:(NSEvent *)event {
    [self.window makeFirstResponder:self];
    [self sendMouseKind:@"down" event:event button:0];
}
- (void)mouseUp:(NSEvent *)event          { [self sendMouseKind:@"up" event:event button:0]; }
- (void)mouseDragged:(NSEvent *)event     { [self sendMouseKind:@"drag" event:event button:0]; }
- (void)rightMouseDown:(NSEvent *)event   { [self.window makeFirstResponder:self]; [self sendMouseKind:@"down" event:event button:1]; }
- (void)rightMouseUp:(NSEvent *)event     { [self sendMouseKind:@"up" event:event button:1]; }
- (void)otherMouseDown:(NSEvent *)event   { [self sendMouseKind:@"down" event:event button:(int)event.buttonNumber]; }
- (void)otherMouseUp:(NSEvent *)event     { [self sendMouseKind:@"up" event:event button:(int)event.buttonNumber]; }
- (void)mouseMoved:(NSEvent *)event {
    CFTimeInterval now = CACurrentMediaTime();
    if (now - _lastMoveSentTime < 0.016) return;
    _lastMoveSentTime = now;
    [self sendMouseKind:@"move" event:event button:0];
}
- (void)mouseEntered:(NSEvent *)event     { [self sendMouseKind:@"enter" event:event button:0]; }
- (void)mouseExited:(NSEvent *)event      { [self sendMouseKind:@"exit" event:event button:0]; }

- (void)scrollWheel:(NSEvent *)event {
    NSPoint p = [self pluginPointForEvent:event];
    [_transport sendType:MFMsgWheelEvent requestId:0 json:@{
        @"instanceId": _instanceId,
        @"x": @(p.x),
        @"y": @(p.y),
        @"deltaX": @(event.scrollingDeltaX),
        @"deltaY": @(event.scrollingDeltaY),
        @"deltaZ": @(event.deltaZ),
        @"modifiers": @((uint32_t)event.modifierFlags)
    } binary:nil];
}

- (void)keyDown:(NSEvent *)event {
    [_transport sendType:MFMsgKeyEvent requestId:0 json:@{
        @"instanceId": _instanceId,
        @"kind": @"down",
        @"keyCode": @(event.keyCode),
        @"characters": event.characters ?: @"",
        @"charactersIgnoringModifiers": event.charactersIgnoringModifiers ?: @"",
        @"isRepeat": @(event.isARepeat),
        @"modifiers": @((uint32_t)event.modifierFlags)
    } binary:nil];
}

- (void)keyUp:(NSEvent *)event {
    [_transport sendType:MFMsgKeyEvent requestId:0 json:@{
        @"instanceId": _instanceId,
        @"kind": @"up",
        @"keyCode": @(event.keyCode),
        @"characters": event.characters ?: @"",
        @"charactersIgnoringModifiers": event.charactersIgnoringModifiers ?: @"",
        @"isRepeat": @NO,
        @"modifiers": @((uint32_t)event.modifierFlags)
    } binary:nil];
}

- (void)flagsChanged:(NSEvent *)event {
    [_transport sendType:MFMsgKeyEvent requestId:0 json:@{
        @"instanceId": _instanceId,
        @"kind": @"flags",
        @"keyCode": @(event.keyCode),
        @"modifiers": @((uint32_t)event.modifierFlags)
    } binary:nil];
}

- (BOOL)becomeFirstResponder {
    [_transport sendType:MFMsgFocusEvent requestId:0 json:@{
        @"instanceId": _instanceId, @"window": @NO, @"focused": @YES
    } binary:nil];
    return YES;
}

- (BOOL)resignFirstResponder {
    [_transport sendType:MFMsgFocusEvent requestId:0 json:@{
        @"instanceId": _instanceId, @"window": @NO, @"focused": @NO
    } binary:nil];
    return YES;
}

@end

@interface MFFlashOverlayManager () {
    __weak MFIPCTransport *_transport;
    MFFlashOverlayRootView *_overlayView;
    NSMutableDictionary<NSString *, MFFlashPluginView *> *_views;
}
@end

@implementation MFFlashOverlayManager

- (instancetype)initWithTransport:(MFIPCTransport *)transport {
    self = [super init];
    if (self) {
        _transport = transport;
        _overlayView = [[MFFlashOverlayRootView alloc] initWithFrame:NSZeroRect];
        _overlayView.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
        _views = [NSMutableDictionary dictionary];
    }
    return self;
}

- (NSUInteger)activeCount {
    return _views.count;
}

- (void)setManualHidden:(BOOL)manualHidden {
    _manualHidden = manualHidden;
    _overlayView.hidden = manualHidden;
}

- (void)attachOverlayToContainer:(NSView *)containerView {
    containerView.wantsLayer = YES;
    _overlayView.frame = containerView.bounds;
    _overlayView.wantsLayer = YES;
    if (@available(macOS 14.0, *)) {
        _overlayView.clipsToBounds = YES;
    }
    [containerView addSubview:_overlayView positioned:NSWindowAbove relativeTo:nil];
    _overlayView.layer.masksToBounds = YES;
    _overlayView.layer.zPosition = 1000;
}

- (void)setOverlayFrame:(NSRect)frame {
    if (!NSEqualRects(_overlayView.frame, frame)) {
        _overlayView.frame = frame;
    }
    if (_overlayView.layer) {
        _overlayView.layer.masksToBounds = YES;
        _overlayView.layer.zPosition = 1000;
    }
}

- (void)createOrUpdateViewForInstanceId:(NSString *)instanceId
                              contextId:(uint32_t)contextId
                             renderMode:(NSString *)renderMode
                               geometry:(NSDictionary *)geom {
    MFFlashPluginView *v = _views[instanceId];
    if (v) {
        [v removeFromSuperview];
    }
    v = [[MFFlashPluginView alloc] initWithInstanceId:instanceId
                                            transport:_transport
                                            contextId:contextId
                                           renderMode:renderMode];
    _views[instanceId] = v;
    [_overlayView addSubview:v];
    if (geom) [v applyGeometry:geom];
}

- (void)updateGeometryForInstanceId:(NSString *)instanceId geometry:(NSDictionary *)geom {
    MFFlashPluginView *v = _views[instanceId];
    if (v && geom) [v applyGeometry:geom];
}

- (void)updateBitmapFrameForInstanceId:(NSString *)instanceId
                                pixels:(NSData *)pixels
                            pixelWidth:(int)pw
                           pixelHeight:(int)ph
                           bytesPerRow:(size_t)bpr {
    MFFlashPluginView *v = _views[instanceId];
    if (v) [v updateBitmapPixels:pixels width:pw height:ph bytesPerRow:bpr];
}

- (void)removeViewForInstanceId:(NSString *)instanceId {
    MFFlashPluginView *v = _views[instanceId];
    if (!v) return;
    [v removeFromSuperview];
    [_views removeObjectForKey:instanceId];
}

- (void)removeAllViews {
    for (MFFlashPluginView *v in _views.allValues) {
        [v removeFromSuperview];
    }
    [_views removeAllObjects];
}

@end
