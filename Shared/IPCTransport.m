#import "IPCTransport.h"
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include <errno.h>
#include <stdatomic.h>

@implementation MFIPCMessage
@end

@interface MFIPCTransport () {
    int _listenFd;
    int _connFd;
    NSString *_socketPath;
    _Atomic uint32_t _seq;
    BOOL _closed;
    BOOL _connected;
    NSLock *_writeLock;

    NSCondition *_inboxCond;
    NSMutableArray<MFIPCMessage *> *_inbox;
    NSInteger _syncWaitDepth;
    BOOL _drainScheduled;
}
@end

static BOOL writeAll(int fd, const uint8_t *buf, size_t len) {
    size_t sent = 0;
    while (sent < len) {
        ssize_t n = write(fd, buf + sent, len - sent);
        if (n < 0) {
            if (errno == EINTR) continue;
            return NO;
        }
        if (n == 0) return NO;
        sent += (size_t)n;
    }
    return YES;
}

static BOOL readAll(int fd, uint8_t *buf, size_t len) {
    size_t got = 0;
    while (got < len) {
        ssize_t n = read(fd, buf + got, len - got);
        if (n < 0) {
            if (errno == EINTR) continue;
            return NO;
        }
        if (n == 0) return NO;
        got += (size_t)n;
    }
    return YES;
}

@implementation MFIPCTransport

- (instancetype)init {
    self = [super init];
    if (self) {
        _listenFd = -1;
        _connFd = -1;
        atomic_init(&_seq, 1);
        _writeLock = [[NSLock alloc] init];
        _inboxCond = [[NSCondition alloc] init];
        _inbox = [NSMutableArray array];
    }
    return self;
}

- (void)dealloc {
    [self close];
}

- (BOOL)isConnected {
    return _connected && !_closed;
}

- (uint32_t)nextRequestId {
    return atomic_fetch_add(&_seq, 1);
}

- (BOOL)listenAtPath:(NSString *)socketPath error:(NSError **)error {
    unlink(socketPath.UTF8String);
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) {
        if (error) *error = [NSError errorWithDomain:NSPOSIXErrorDomain code:errno userInfo:nil];
        return NO;
    }

    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));

    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    strncpy(addr.sun_path, socketPath.UTF8String, sizeof(addr.sun_path) - 1);

    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0 || listen(fd, 4) < 0) {
        int e = errno;
        close(fd);
        if (error) *error = [NSError errorWithDomain:NSPOSIXErrorDomain code:e userInfo:nil];
        return NO;
    }

    _listenFd = fd;
    _socketPath = [socketPath copy];

    __weak typeof(self) weakSelf = self;
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INTERACTIVE, 0), ^{
        __strong typeof(weakSelf) strongSelf = weakSelf;
        if (!strongSelf) return;
        int clientFd = accept(strongSelf->_listenFd, NULL, NULL);
        if (clientFd < 0) return;
        int flag = 1;
        setsockopt(clientFd, SOL_SOCKET, SO_NOSIGPIPE, &flag, sizeof(flag));
        strongSelf->_connFd = clientFd;
        strongSelf->_connected = YES;
        dispatch_async(dispatch_get_main_queue(), ^{
            if (strongSelf.onConnect) strongSelf.onConnect();
        });
        [strongSelf startReaderLoop];
    });
    return YES;
}

- (BOOL)connectToPath:(NSString *)socketPath error:(NSError **)error {
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) {
        if (error) *error = [NSError errorWithDomain:NSPOSIXErrorDomain code:errno userInfo:nil];
        return NO;
    }
    int flag = 1;
    setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &flag, sizeof(flag));

    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    strncpy(addr.sun_path, socketPath.UTF8String, sizeof(addr.sun_path) - 1);

    if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        int e = errno;
        close(fd);
        if (error) *error = [NSError errorWithDomain:NSPOSIXErrorDomain code:e userInfo:nil];
        return NO;
    }

    _connFd = fd;
    _connected = YES;
    [self startReaderLoop];
    return YES;
}

- (void)startReaderLoop {
    __weak typeof(self) weakSelf = self;
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INTERACTIVE, 0), ^{
        __strong typeof(weakSelf) s = weakSelf;
        if (!s) return;
        while (!s->_closed && s->_connFd >= 0) {
            uint32_t netBodyLen = 0;
            if (!readAll(s->_connFd, (uint8_t *)&netBodyLen, 4)) break;
            uint32_t bodyLen = ntohl(netBodyLen);
            if (bodyLen < 12 || bodyLen > 128 * 1024 * 1024) break;

            uint8_t *body = (uint8_t *)malloc(bodyLen);
            if (!body) break;
            if (!readAll(s->_connFd, body, bodyLen)) {
                free(body);
                break;
            }

            uint32_t msgType = ntohl(*(uint32_t *)(body + 0));
            uint32_t reqId   = ntohl(*(uint32_t *)(body + 4));
            uint32_t jsonLen = ntohl(*(uint32_t *)(body + 8));
            if (12 + jsonLen > bodyLen) {
                free(body);
                break;
            }

            MFIPCMessage *msg = [[MFIPCMessage alloc] init];
            msg.type = (MFIPCMessageType)msgType;
            msg.requestId = reqId;
            if (jsonLen > 0) {
                NSData *jd = [NSData dataWithBytes:body + 12 length:jsonLen];
                id obj = [NSJSONSerialization JSONObjectWithData:jd options:0 error:nil];
                if ([obj isKindOfClass:[NSDictionary class]]) {
                    msg.json = obj;
                }
            }
            uint32_t binLen = bodyLen - 12 - jsonLen;
            if (binLen > 0) {
                msg.binary = [NSData dataWithBytes:body + 12 + jsonLen length:binLen];
            }
            free(body);

            [s->_inboxCond lock];
            [s->_inbox addObject:msg];
            [s->_inboxCond broadcast];
            BOOL shouldSchedule = (s->_syncWaitDepth == 0 && !s->_drainScheduled);
            if (shouldSchedule) {
                s->_drainScheduled = YES;
            }
            [s->_inboxCond unlock];

            if (shouldSchedule) {
                dispatch_async(dispatch_get_main_queue(), ^{
                    [s drainInboxOnMainThread];
                });
            }
        }

        s->_connected = NO;
        [s->_inboxCond lock];
        [s->_inboxCond broadcast];
        [s->_inboxCond unlock];

        dispatch_async(dispatch_get_main_queue(), ^{
            if (s.onDisconnect) s.onDisconnect();
        });
    });
}

- (void)drainInboxOnMainThread {
    while (YES) {
        MFIPCMessage *next = nil;
        [_inboxCond lock];
        if (_syncWaitDepth > 0) {
            _drainScheduled = NO;
            [_inboxCond unlock];
            return;
        }
        if (_inbox.count > 0) {
            next = _inbox.firstObject;
            [_inbox removeObjectAtIndex:0];
        } else {
            _drainScheduled = NO;
        }
        [_inboxCond unlock];

        if (!next) break;
        if (self.onMessage) {
            self.onMessage(next);
        }
    }
}

- (BOOL)sendType:(MFIPCMessageType)type
       requestId:(uint32_t)requestId
            json:(nullable NSDictionary *)json
          binary:(nullable NSData *)binary {
    if (_closed || _connFd < 0) return NO;

    NSData *jsonData = nil;
    if (json) {
        jsonData = [NSJSONSerialization dataWithJSONObject:json options:0 error:nil];
    }
    uint32_t jsonLen = (uint32_t)jsonData.length;
    uint32_t binLen = (uint32_t)binary.length;
    uint32_t bodyLen = 12 + jsonLen + binLen;

    uint32_t hdr[4] = {
        htonl(bodyLen),
        htonl((uint32_t)type),
        htonl(requestId),
        htonl(jsonLen)
    };

    [_writeLock lock];
    BOOL ok = writeAll(_connFd, (const uint8_t *)hdr, sizeof(hdr));
    if (ok && jsonLen > 0) {
        ok = writeAll(_connFd, (const uint8_t *)jsonData.bytes, jsonLen);
    }
    if (ok && binLen > 0) {
        ok = writeAll(_connFd, (const uint8_t *)binary.bytes, binLen);
    }
    [_writeLock unlock];
    return ok;
}

- (nullable MFIPCMessage *)waitForReplyToRequestId:(uint32_t)requestId
                                    matchingTypes:(NSArray<NSNumber *> *)replyTypes
                                          timeout:(NSTimeInterval)timeoutSeconds
                                 reentrantHandler:(nullable MFIPCMessageHandler)reentrantHandler {
    NSDate *deadline = [NSDate dateWithTimeIntervalSinceNow:timeoutSeconds];
    [_inboxCond lock];
    _syncWaitDepth++;
    [_inboxCond unlock];

    MFIPCMessage *result = nil;
    NSMutableArray<MFIPCMessage *> *deferred = [NSMutableArray array];

    while (YES) {
        MFIPCMessage *incoming = nil;
        [_inboxCond lock];
        while (_inbox.count == 0 && _connected && !_closed) {
            if (![_inboxCond waitUntilDate:deadline]) {
                break;
            }
        }
        // Scan inbox for exact matching reply first
        NSUInteger matchIdx = NSNotFound;
        for (NSUInteger i = 0; i < _inbox.count; i++) {
            MFIPCMessage *m = _inbox[i];
            if (m.requestId == requestId && [replyTypes containsObject:@(m.type)]) {
                matchIdx = i;
                break;
            }
        }
        if (matchIdx != NSNotFound) {
            result = _inbox[matchIdx];
            [_inbox removeObjectAtIndex:matchIdx];
            [_inboxCond unlock];
            break;
        }
        if (_inbox.count > 0) {
            incoming = _inbox.firstObject;
            [_inbox removeObjectAtIndex:0];
        }
        BOOL done = (!_connected || _closed || [[NSDate date] compare:deadline] != NSOrderedAscending);
        [_inboxCond unlock];

        if (incoming) {
            if (reentrantHandler) {
                reentrantHandler(incoming);
            } else {
                [deferred addObject:incoming];
            }
        } else if (done) {
            break;
        }
    }

    [_inboxCond lock];
    if (deferred.count > 0) {
        NSIndexSet *idxs = [NSIndexSet indexSetWithIndexesInRange:NSMakeRange(0, deferred.count)];
        [_inbox insertObjects:deferred atIndexes:idxs];
    }
    _syncWaitDepth--;
    BOOL shouldDrain = (_syncWaitDepth == 0 && _inbox.count > 0 && !_drainScheduled);
    if (shouldDrain) _drainScheduled = YES;
    [_inboxCond unlock];

    if (shouldDrain) {
        dispatch_async(dispatch_get_main_queue(), ^{
            [self drainInboxOnMainThread];
        });
    }
    return result;
}

- (nullable MFIPCMessage *)sendSyncType:(MFIPCMessageType)type
                                   json:(nullable NSDictionary *)json
                                 binary:(nullable NSData *)binary
                              replyType:(MFIPCMessageType)replyType
                                timeout:(NSTimeInterval)timeoutSeconds
                       reentrantHandler:(nullable MFIPCMessageHandler)reentrantHandler {
    uint32_t reqId = [self nextRequestId];
    if (![self sendType:type requestId:reqId json:json binary:binary]) {
        return nil;
    }
    return [self waitForReplyToRequestId:reqId
                           matchingTypes:@[@(replyType)]
                                 timeout:timeoutSeconds
                        reentrantHandler:reentrantHandler];
}

- (void)close {
    _closed = YES;
    _connected = NO;
    if (_connFd >= 0) {
        shutdown(_connFd, SHUT_RDWR);
        close(_connFd);
        _connFd = -1;
    }
    if (_listenFd >= 0) {
        close(_listenFd);
        _listenFd = -1;
    }
    if (_socketPath) {
        unlink(_socketPath.UTF8String);
        _socketPath = nil;
    }
    [_inboxCond lock];
    [_inboxCond broadcast];
    [_inboxCond unlock];
}

@end
