#import "HelperProcessManager.h"
#include <unistd.h>

@interface MFHelperProcessManager () {
    NSTask *_task;
    MFIPCTransport *_transport;
    NSString *_socketPath;
    NSString *_helperPath;
    NSString *_pluginPath;
    BOOL _stopping;
}
@end

@implementation MFHelperProcessManager

- (BOOL)isRunning {
    return _task.isRunning && _transport.isConnected;
}

- (BOOL)startWithHelperPath:(NSString *)helperPath
                 pluginPath:(NSString *)pluginPath
                      error:(NSError **)error {
    [self stop];
    _stopping = NO;
    _helperPath = [helperPath copy];
    _pluginPath = [pluginPath copy];

    _socketPath = [NSString stringWithFormat:@"/tmp/macflash_%d_%u.sock", getpid(), arc4random()];
    _transport = [[MFIPCTransport alloc] init];

    __weak typeof(self) weakSelf = self;
    _transport.onConnect = ^{
        __strong typeof(weakSelf) s = weakSelf;
        if (!s || s->_stopping) return;
        if (s.onStateChanged) s.onStateChanged(YES, @"x86_64 Helper Ready (Rosetta 2)");
    };
    _transport.onMessage = ^(MFIPCMessage *msg) {
        __strong typeof(weakSelf) s = weakSelf;
        if (s && s.onMessage) s.onMessage(msg);
    };
    _transport.onDisconnect = ^{
        __strong typeof(weakSelf) s = weakSelf;
        if (!s || s->_stopping) return;
        if (s.onStateChanged) s.onStateChanged(NO, @"Helper disconnected");
    };

    if (![_transport listenAtPath:_socketPath error:error]) {
        return NO;
    }

    _task = [[NSTask alloc] init];
    _task.executableURL = [NSURL fileURLWithPath:helperPath];
    _task.arguments = @[
        @"--socket", _socketPath,
        @"--plugin", pluginPath,
        @"--parent-pid", [NSString stringWithFormat:@"%d", getpid()]
    ];

    NSMutableDictionary *env = [NSProcessInfo.processInfo.environment mutableCopy];
    // Optional time-freeze hook support if MACFLASH_FREEZE_EPOCH is set by caller
    if (env[@"MACFLASH_FREEZE_EPOCH"]) {
        NSString *hookLib = [[helperPath stringByDeletingLastPathComponent]
                             stringByAppendingPathComponent:@"libTimeFreezeHook.dylib"];
        if ([[NSFileManager defaultManager] fileExistsAtPath:hookLib]) {
            env[@"DYLD_INSERT_LIBRARIES"] = hookLib;
        }
    }
    _task.environment = env;

    _task.terminationHandler = ^(NSTask *t) {
        dispatch_async(dispatch_get_main_queue(), ^{
            __strong typeof(weakSelf) s = weakSelf;
            if (!s || s->_stopping) return;
            NSString *status = [NSString stringWithFormat:@"Helper exited (%d)", t.terminationStatus];
            if (s.onStateChanged) s.onStateChanged(NO, status);
        });
    };

    if (![_task launchAndReturnError:error]) {
        [_transport close];
        _transport = nil;
        return NO;
    }

    if (self.onStateChanged) {
        self.onStateChanged(_transport.isConnected,
                            _transport.isConnected ? @"x86_64 Helper Ready (Rosetta 2)" : @"Starting x86_64 Helper (Rosetta 2)...");
    }
    return YES;
}

- (void)stop {
    _stopping = YES;
    if (_transport) {
        [_transport close];
        _transport = nil;
    }
    if (_task && _task.isRunning) {
        [_task terminate];
    }
    _task = nil;
    if (_socketPath) {
        unlink(_socketPath.UTF8String);
        _socketPath = nil;
    }
}

- (void)dealloc {
    [self stop];
}

@end
