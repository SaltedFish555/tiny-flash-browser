#import <Cocoa/Cocoa.h>
#import "../Shared/IPCTransport.h"
#import "PluginLoader.h"
#include <unistd.h>
#include <signal.h>
#include <execinfo.h>
#include <pthread/qos.h>

static dispatch_source_t gParentWatchdog = nil;
static id gActivityToken = nil;

static void crashHandler(int sig) {
    void *frames[40];
    int n = backtrace(frames, 40);
    fprintf(stderr, "\n[Helper][CRASH] signal=%d frames=%d\n", sig, n);
    backtrace_symbols_fd(frames, n, STDERR_FILENO);
    _exit(128 + sig);
}

static void startParentWatchdog(pid_t parentPid) {
    if (parentPid <= 1) return;
    gParentWatchdog = dispatch_source_create(DISPATCH_SOURCE_TYPE_PROC,
                                             (uintptr_t)parentPid,
                                             DISPATCH_PROC_EXIT,
                                             dispatch_get_main_queue());
    if (!gParentWatchdog) return;
    dispatch_source_set_event_handler(gParentWatchdog, ^{
        fprintf(stderr, "[Helper] Parent process %d exited; shutting down.\n", parentPid);
        alarm(1); // Never hang as a zombie burning CPU if Adobe Flash stalls in NP_Shutdown
        [[MFPluginLoader sharedLoader] shutdown];
        _exit(0);
    });
    dispatch_resume(gParentWatchdog);
}

int main(int argc, const char *argv[]) {
    @autoreleasepool {
        signal(SIGPIPE, SIG_IGN);
        signal(SIGSEGV, crashHandler);
        signal(SIGBUS, crashHandler);
        signal(SIGABRT, crashHandler);

        NSString *socketPath = nil;
        NSString *pluginPath = nil;
        pid_t parentPid = getppid();

        for (int i = 1; i < argc; i++) {
            if (strcmp(argv[i], "--socket") == 0 && i + 1 < argc) {
                socketPath = [NSString stringWithUTF8String:argv[++i]];
            } else if (strcmp(argv[i], "--plugin") == 0 && i + 1 < argc) {
                pluginPath = [NSString stringWithUTF8String:argv[++i]];
            } else if (strcmp(argv[i], "--parent-pid") == 0 && i + 1 < argc) {
                parentPid = (pid_t)atoi(argv[++i]);
            }
        }

        if (socketPath.length == 0 || pluginPath.length == 0) {
            fprintf(stderr, "Usage: MacFlashPluginHost --socket <path> --plugin <Flash Player.plugin>\n");
            return 2;
        }

        // Initialize Cocoa & WindowServer connection without showing a Dock icon
        [NSApplication sharedApplication];
        [NSApp setActivationPolicy:NSApplicationActivationPolicyProhibited];
        [NSApp finishLaunching];

        // Prevent macOS App Nap / Timer Coalescing / E-core throttling on this background helper
        gActivityToken = [[NSProcessInfo processInfo]
            beginActivityWithOptions:(NSActivityUserInitiated | NSActivityLatencyCritical)
                              reason:@"Real-time Flash plugin rendering"];
        pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);

        startParentWatchdog(parentPid);

        NSError *err = nil;
        MFPluginLoader *loader = [MFPluginLoader sharedLoader];
        if (![loader loadPluginAtPath:pluginPath error:&err]) {
            fprintf(stderr, "[Helper] Failed to load plugin: %s\n", err.localizedDescription.UTF8String);
            return 1;
        }

        MFIPCTransport *transport = [[MFIPCTransport alloc] init];
        loader.transport = transport;

        transport.onMessage = ^(MFIPCMessage *msg) {
            [loader handleIncomingMessage:msg];
        };
        transport.onDisconnect = ^{
            fprintf(stderr, "[Helper] IPC disconnected; exiting.\n");
            alarm(1);
            [loader shutdown];
            _exit(0);
        };

        // Retry connect briefly while HostApp opens its listening socket
        BOOL connected = NO;
        for (int attempt = 0; attempt < 40; attempt++) {
            if ([transport connectToPath:socketPath error:&err]) {
                connected = YES;
                break;
            }
            usleep(50000);
        }
        if (!connected) {
            fprintf(stderr, "[Helper] Failed to connect to %s: %s\n",
                    socketPath.UTF8String, err.localizedDescription.UTF8String);
            [loader shutdown];
            return 1;
        }

        fprintf(stderr, "[Helper] Connected to %s (pid=%d, x86_64)\n", socketPath.UTF8String, getpid());
        [NSApp run];
        [loader shutdown];
    }
    return 0;
}
