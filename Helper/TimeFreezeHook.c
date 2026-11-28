// Optional time-freeze interposer for Flash plugins with EOL timebombs (>= 32.0.0.387).
// Not injected by default because bundled 32.0.0.371 has no timebomb.
// Enable via MACFLASH_FREEZE_EPOCH=<unix_timestamp> + DYLD_INSERT_LIBRARIES=libTimeFreezeHook.dylib

#include <stdlib.h>
#include <time.h>
#include <sys/time.h>
#include <CoreFoundation/CoreFoundation.h>

#define DYLD_INTERPOSE(_replacement, _replacee) \
    __attribute__((used)) static struct { const void *replacement; const void *replacee; } \
    _interpose_##_replacee __attribute__((section("__DATA,__interpose"))) = { \
        (const void *)(unsigned long)&_replacement, \
        (const void *)(unsigned long)&_replacee \
    };

static time_t targetFreezeEpoch(void) {
    static time_t cached = 0;
    static int initialized = 0;
    if (!initialized) {
        initialized = 1;
        const char *env = getenv("MACFLASH_FREEZE_EPOCH");
        if (env && *env) {
            cached = (time_t)strtoll(env, NULL, 10);
        }
    }
    return cached;
}

static time_t hooked_time(time_t *tloc) {
    time_t f = targetFreezeEpoch();
    if (f > 0) {
        if (tloc) *tloc = f;
        return f;
    }
    return time(tloc);
}

static int hooked_gettimeofday(struct timeval *tv, void *tz) {
    int r = gettimeofday(tv, tz);
    time_t f = targetFreezeEpoch();
    if (r == 0 && tv && f > 0) {
        tv->tv_sec = f;
    }
    return r;
}

static CFAbsoluteTime hooked_CFAbsoluteTimeGetCurrent(void) {
    time_t f = targetFreezeEpoch();
    if (f > 0) {
        return (CFAbsoluteTime)f - kCFAbsoluteTimeIntervalSince1970;
    }
    return CFAbsoluteTimeGetCurrent();
}

DYLD_INTERPOSE(hooked_time, time)
DYLD_INTERPOSE(hooked_gettimeofday, gettimeofday)
DYLD_INTERPOSE(hooked_CFAbsoluteTimeGetCurrent, CFAbsoluteTimeGetCurrent)
