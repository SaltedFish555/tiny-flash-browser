#import "NPRuntimeBridge.h"
#import "PluginInstance.h"
#import "PluginLoader.h"
#import "../Shared/IPCTransport.h"
#include <pthread.h>
#include <string.h>

#pragma mark - Interned NPIdentifier Table

typedef struct MFIdentEntry {
    bool isString;
    int32_t intVal;
    char *strVal;
} MFIdentEntry;

static pthread_mutex_t gIdentLock = PTHREAD_MUTEX_INITIALIZER;
static NSMutableDictionary<NSString *, NSValue *> *gStringIdents = nil;
static NSMutableDictionary<NSNumber *, NSValue *> *gIntIdents = nil;

static void ensureIdentTables(void) {
    if (!gStringIdents) {
        gStringIdents = [NSMutableDictionary dictionary];
        gIntIdents = [NSMutableDictionary dictionary];
    }
}

static NPIdentifier mf_getstringidentifier(const NPUTF8 *name) {
    if (!name) return NULL;
    pthread_mutex_lock(&gIdentLock);
    ensureIdentTables();
    NSString *key = [NSString stringWithUTF8String:name];
    NSValue *existing = key ? gStringIdents[key] : nil;
    if (existing) {
        NPIdentifier r = existing.pointerValue;
        pthread_mutex_unlock(&gIdentLock);
        return r;
    }
    MFIdentEntry *e = calloc(1, sizeof(MFIdentEntry));
    e->isString = true;
    e->strVal = strdup(name);
    if (key) gStringIdents[key] = [NSValue valueWithPointer:e];
    pthread_mutex_unlock(&gIdentLock);
    return (NPIdentifier)e;
}

static void mf_getstringidentifiers(const NPUTF8 **names, int32_t nameCount, NPIdentifier *identifiers) {
    for (int32_t i = 0; i < nameCount; i++) {
        identifiers[i] = mf_getstringidentifier(names[i]);
    }
}

static NPIdentifier mf_getintidentifier(int32_t intid) {
    pthread_mutex_lock(&gIdentLock);
    ensureIdentTables();
    NSNumber *key = @(intid);
    NSValue *existing = gIntIdents[key];
    if (existing) {
        NPIdentifier r = existing.pointerValue;
        pthread_mutex_unlock(&gIdentLock);
        return r;
    }
    MFIdentEntry *e = calloc(1, sizeof(MFIdentEntry));
    e->isString = false;
    e->intVal = intid;
    gIntIdents[key] = [NSValue valueWithPointer:e];
    pthread_mutex_unlock(&gIdentLock);
    return (NPIdentifier)e;
}

static bool mf_identifierisstring(NPIdentifier identifier) {
    if (!identifier) return false;
    return ((MFIdentEntry *)identifier)->isString;
}

static NPUTF8 *mf_utf8fromidentifier(NPIdentifier identifier) {
    if (!identifier) return NULL;
    MFIdentEntry *e = (MFIdentEntry *)identifier;
    if (!e->isString || !e->strVal) return NULL;
    size_t len = strlen(e->strVal);
    char *copy = malloc(len + 1);
    if (copy) memcpy(copy, e->strVal, len + 1);
    return copy;
}

static int32_t mf_intfromidentifier(NPIdentifier identifier) {
    if (!identifier) return 0;
    MFIdentEntry *e = (MFIdentEntry *)identifier;
    return e->isString ? 0 : e->intVal;
}

static NSString *nsStringFromIdent(NPIdentifier ident) {
    if (!ident) return @"";
    MFIdentEntry *e = (MFIdentEntry *)ident;
    if (e->isString && e->strVal) {
        return [NSString stringWithUTF8String:e->strVal] ?: @"";
    }
    return [NSString stringWithFormat:@"%d", e->intVal];
}

#pragma mark - NPObject / NPVariant Utilities

static NPObject *mf_createobject(NPP npp, NPClass *aClass) {
    if (!aClass) return NULL;
    NPObject *obj = aClass->allocate ? aClass->allocate(npp, aClass) : (NPObject *)calloc(1, sizeof(NPObject));
    if (obj) {
        obj->_class = aClass;
        obj->referenceCount = 1;
    }
    return obj;
}

static NPObject *mf_retainobject(NPObject *npobj) {
    if (npobj) npobj->referenceCount++;
    return npobj;
}

static void mf_releaseobject(NPObject *npobj) {
    if (!npobj) return;
    if (npobj->referenceCount > 0) npobj->referenceCount--;
    if (npobj->referenceCount == 0) {
        if (npobj->_class && npobj->_class->deallocate) {
            npobj->_class->deallocate(npobj);
        } else {
            free(npobj);
        }
    }
}

static void mf_releasevariantvalue(NPVariant *variant) {
    if (!variant) return;
    if (variant->type == NPVariantType_String) {
        if (variant->value.stringValue.UTF8Characters) {
            free((void *)variant->value.stringValue.UTF8Characters);
            variant->value.stringValue.UTF8Characters = NULL;
            variant->value.stringValue.UTF8Length = 0;
        }
    } else if (variant->type == NPVariantType_Object) {
        if (variant->value.objectValue) {
            mf_releaseobject(variant->value.objectValue);
            variant->value.objectValue = NULL;
        }
    }
    variant->type = NPVariantType_Void;
}

static void setNPVariantString(NPVariant *v, NSString *str) {
    if (!v) return;
    if (!str) {
        NULL_TO_NPVARIANT(*v);
        return;
    }
    NSData *d = [str dataUsingEncoding:NSUTF8StringEncoding];
    uint32_t len = (uint32_t)d.length;
    char *buf = malloc(len + 1);
    if (len > 0) memcpy(buf, d.bytes, len);
    buf[len] = '\0';
    v->type = NPVariantType_String;
    v->value.stringValue.UTF8Characters = buf;
    v->value.stringValue.UTF8Length = len;
}

static NSDictionary *encodeVariantToJSON(const NPVariant *v) {
    if (!v) return @{@"t": @"void"};
    switch (v->type) {
        case NPVariantType_Void:   return @{@"t": @"void"};
        case NPVariantType_Null:   return @{@"t": @"null"};
        case NPVariantType_Bool:   return @{@"t": @"bool", @"v": @(v->value.boolValue)};
        case NPVariantType_Int32:  return @{@"t": @"int", @"v": @(v->value.intValue)};
        case NPVariantType_Double: return @{@"t": @"double", @"v": @(v->value.doubleValue)};
        case NPVariantType_String: {
            NSString *s = @"";
            if (v->value.stringValue.UTF8Characters && v->value.stringValue.UTF8Length > 0) {
                s = [[NSString alloc] initWithBytes:v->value.stringValue.UTF8Characters
                                             length:v->value.stringValue.UTF8Length
                                           encoding:NSUTF8StringEncoding] ?: @"";
            }
            return @{@"t": @"string", @"v": s};
        }
        case NPVariantType_Object:
            return @{@"t": @"object"};
    }
}

static void decodeJSONToVariant(NSDictionary *j, NPVariant *outVar) {
    if (!outVar) return;
    VOID_TO_NPVARIANT(*outVar);
    if (![j isKindOfClass:[NSDictionary class]]) return;
    NSString *t = j[@"t"];
    id val = j[@"v"];
    if ([t isEqualToString:@"null"]) {
        NULL_TO_NPVARIANT(*outVar);
    } else if ([t isEqualToString:@"bool"]) {
        BOOLEAN_TO_NPVARIANT([val boolValue], *outVar);
    } else if ([t isEqualToString:@"int"]) {
        INT32_TO_NPVARIANT([val intValue], *outVar);
    } else if ([t isEqualToString:@"double"]) {
        DOUBLE_TO_NPVARIANT([val doubleValue], *outVar);
    } else if ([t isEqualToString:@"string"]) {
        setNPVariantString(outVar, [val isKindOfClass:[NSString class]] ? val : [val description]);
    } else {
        VOID_TO_NPVARIANT(*outVar);
    }
}

#pragma mark - Host Proxy NPObject (window, document, location, element, navigator)

typedef struct MFHostNPObject {
    NPObject header;
    __unsafe_unretained MFNPRuntimeBridge *bridge;
    char *jsExpr; // e.g. "window", "window.location", "document", "document.getElementById('...')"
} MFHostNPObject;

static NPClass gHostObjectClass;

static NPObject *createHostProxyObject(MFNPRuntimeBridge *bridge, NSString *jsExpr);

@interface MFNPRuntimeBridge () {
    __weak MFPluginInstance *_instance;
    NPObject *_windowObj;
    NPObject *_elementObj;
    NSMutableArray<NSNumber *> *_trampolineStack;
    BOOL _invalidated;
}
- (BOOL)hostGetProperty:(NSString *)prop onExpr:(NSString *)expr result:(NPVariant *)result;
- (BOOL)hostSetProperty:(NSString *)prop onExpr:(NSString *)expr value:(const NPVariant *)value;
- (BOOL)hostInvoke:(NSString *)method onExpr:(NSString *)expr args:(const NPVariant *)args count:(uint32_t)count result:(NPVariant *)result;
- (BOOL)hostHasProperty:(NSString *)prop onExpr:(NSString *)expr;
@end

static NPObject *host_allocate(NPP npp, NPClass *aClass) {
    return (NPObject *)calloc(1, sizeof(MFHostNPObject));
}

static void host_deallocate(NPObject *npobj) {
    MFHostNPObject *h = (MFHostNPObject *)npobj;
    if (h->jsExpr) free(h->jsExpr);
    free(h);
}

static bool host_hasProperty(NPObject *npobj, NPIdentifier name) {
    MFHostNPObject *h = (MFHostNPObject *)npobj;
    if (!h->bridge) return false;
    return [h->bridge hostHasProperty:nsStringFromIdent(name)
                               onExpr:[NSString stringWithUTF8String:h->jsExpr ?: "window"]];
}

static bool host_hasMethod(NPObject *npobj, NPIdentifier name) {
    return true;
}

static bool host_getProperty(NPObject *npobj, NPIdentifier name, NPVariant *result) {
    MFHostNPObject *h = (MFHostNPObject *)npobj;
    if (!h->bridge) return false;
    NSString *p = nsStringFromIdent(name);
    NSString *e = [NSString stringWithUTF8String:h->jsExpr ?: "window"];
    if (getenv("MACFLASH_DEBUG")) fprintf(stderr, "[Helper][DBG] getProperty(%s.%s)\n", e.UTF8String, p.UTF8String);
    return [h->bridge hostGetProperty:p onExpr:e result:result];
}

static bool host_setProperty(NPObject *npobj, NPIdentifier name, const NPVariant *value) {
    MFHostNPObject *h = (MFHostNPObject *)npobj;
    if (!h->bridge) return false;
    return [h->bridge hostSetProperty:nsStringFromIdent(name)
                               onExpr:[NSString stringWithUTF8String:h->jsExpr ?: "window"]
                                value:value];
}

static bool host_invoke(NPObject *npobj, NPIdentifier name, const NPVariant *args, uint32_t argCount, NPVariant *result) {
    MFHostNPObject *h = (MFHostNPObject *)npobj;
    if (!h->bridge) return false;
    NSString *m = nsStringFromIdent(name);
    NSString *e = [NSString stringWithUTF8String:h->jsExpr ?: "window"];
    if (getenv("MACFLASH_DEBUG")) fprintf(stderr, "[Helper][DBG] invoke(%s.%s, argc=%u)\n", e.UTF8String, m.UTF8String, argCount);
    return [h->bridge hostInvoke:m onExpr:e args:args count:argCount result:result];
}

static bool host_invokeDefault(NPObject *npobj, const NPVariant *args, uint32_t argCount, NPVariant *result) {
    return host_invoke(npobj, mf_getstringidentifier(""), args, argCount, result);
}

static NPClass gHostObjectClass = {
    NP_CLASS_STRUCT_VERSION,
    host_allocate,
    host_deallocate,
    NULL,
    host_hasMethod,
    host_invoke,
    host_invokeDefault,
    host_hasProperty,
    host_getProperty,
    host_setProperty,
    NULL,
    NULL,
    NULL
};

static NPObject *createHostProxyObject(MFNPRuntimeBridge *bridge, NSString *jsExpr) {
    MFHostNPObject *obj = (MFHostNPObject *)mf_createobject(NULL, &gHostObjectClass);
    obj->bridge = bridge;
    obj->jsExpr = strdup((jsExpr ?: @"window").UTF8String);
    return (NPObject *)obj;
}

#pragma mark - NPN_* Runtime Dispatch

static bool mf_invoke(NPP npp, NPObject *npobj, NPIdentifier methodName, const NPVariant *args, uint32_t argCount, NPVariant *result) {
    if (!npobj || !npobj->_class || !npobj->_class->invoke) return false;
    return npobj->_class->invoke(npobj, methodName, args, argCount, result);
}

static bool mf_invokeDefault(NPP npp, NPObject *npobj, const NPVariant *args, uint32_t argCount, NPVariant *result) {
    if (!npobj || !npobj->_class || !npobj->_class->invokeDefault) return false;
    return npobj->_class->invokeDefault(npobj, args, argCount, result);
}

static bool mf_evaluate(NPP npp, NPObject *npobj, NPString *script, NPVariant *result) {
    if (result) VOID_TO_NPVARIANT(*result);
    if (!npp || !npp->ndata || !script || !script->UTF8Characters) return false;
    MFPluginInstance *inst = (__bridge MFPluginInstance *)npp->ndata;
    NSString *js = [[NSString alloc] initWithBytes:script->UTF8Characters
                                            length:script->UTF8Length
                                          encoding:NSUTF8StringEncoding];
    if (!js) return false;
    return [inst.runtimeBridge evaluateJavaScriptString:js result:result];
}

static bool mf_getproperty(NPP npp, NPObject *npobj, NPIdentifier propertyName, NPVariant *result) {
    if (result) VOID_TO_NPVARIANT(*result);
    if (!npobj || !npobj->_class || !npobj->_class->getProperty) return false;
    return npobj->_class->getProperty(npobj, propertyName, result);
}

static bool mf_setproperty(NPP npp, NPObject *npobj, NPIdentifier propertyName, const NPVariant *value) {
    if (!npobj || !npobj->_class || !npobj->_class->setProperty) return false;
    return npobj->_class->setProperty(npobj, propertyName, value);
}

static bool mf_removeproperty(NPP npp, NPObject *npobj, NPIdentifier propertyName) {
    if (!npobj || !npobj->_class || !npobj->_class->removeProperty) return false;
    return npobj->_class->removeProperty(npobj, propertyName);
}

static bool mf_hasproperty(NPP npp, NPObject *npobj, NPIdentifier propertyName) {
    if (!npobj || !npobj->_class || !npobj->_class->hasProperty) return false;
    return npobj->_class->hasProperty(npobj, propertyName);
}

static bool mf_hasmethod(NPP npp, NPObject *npobj, NPIdentifier methodName) {
    if (!npobj || !npobj->_class || !npobj->_class->hasMethod) return false;
    return npobj->_class->hasMethod(npobj, methodName);
}

static void mf_setexception(NPObject *npobj, const NPUTF8 *message) {
    if (message) fprintf(stderr, "[Helper][NPRuntime] Exception: %s\n", message);
}

static bool mf_enumerate(NPP npp, NPObject *npobj, NPIdentifier **identifier, uint32_t *count) {
    if (npobj && npobj->_class && npobj->_class->enumerate) {
        return npobj->_class->enumerate(npobj, identifier, count);
    }
    if (identifier) *identifier = NULL;
    if (count) *count = 0;
    return false;
}

static bool mf_construct(NPP npp, NPObject *npobj, const NPVariant *args, uint32_t argCount, NPVariant *result) {
    if (npobj && npobj->_class && npobj->_class->construct) {
        return npobj->_class->construct(npobj, args, argCount, result);
    }
    return false;
}

#pragma mark - MFNPRuntimeBridge Implementation

@implementation MFNPRuntimeBridge

+ (void)populateNetscapeFuncs:(NPNetscapeFuncs *)funcs {
    funcs->getstringidentifier = mf_getstringidentifier;
    funcs->getstringidentifiers = mf_getstringidentifiers;
    funcs->getintidentifier = mf_getintidentifier;
    funcs->identifierisstring = mf_identifierisstring;
    funcs->utf8fromidentifier = mf_utf8fromidentifier;
    funcs->intfromidentifier = mf_intfromidentifier;
    funcs->createobject = mf_createobject;
    funcs->retainobject = mf_retainobject;
    funcs->releaseobject = mf_releaseobject;
    funcs->invoke = mf_invoke;
    funcs->invokeDefault = mf_invokeDefault;
    funcs->evaluate = mf_evaluate;
    funcs->getproperty = mf_getproperty;
    funcs->setproperty = mf_setproperty;
    funcs->removeproperty = mf_removeproperty;
    funcs->hasproperty = mf_hasproperty;
    funcs->hasmethod = mf_hasmethod;
    funcs->releasevariantvalue = mf_releasevariantvalue;
    funcs->setexception = mf_setexception;
    funcs->enumerate = mf_enumerate;
    funcs->construct = mf_construct;
}

- (instancetype)initWithInstance:(MFPluginInstance *)instance {
    self = [super init];
    if (self) {
        _instance = instance;
        _trampolineStack = [NSMutableArray array];
    }
    return self;
}

- (NPObject *)retainWindowObject {
    if (!_windowObj) {
        _windowObj = createHostProxyObject(self, @"window");
    }
    return mf_retainobject(_windowObj);
}

- (NPObject *)retainPluginElementObject {
    if (!_elementObj) {
        MFPluginInstance *inst = _instance;
        NSString *elId = inst.envSnapshot[@"elementId"] ?: inst.instanceId ?: @"";
        NSString *expr = [NSString stringWithFormat:@"window.__macflashGetEl(%@)",
                          [self jsQuotedString:elId]];
        _elementObj = createHostProxyObject(self, expr);
    }
    return mf_retainobject(_elementObj);
}

- (NSString *)jsQuotedString:(NSString *)str {
    NSData *d = [NSJSONSerialization dataWithJSONObject:@[str ?: @""] options:0 error:nil];
    NSString *arr = [[NSString alloc] initWithData:d encoding:NSUTF8StringEncoding];
    if (arr.length >= 2) {
        return [arr substringWithRange:NSMakeRange(1, arr.length - 2)];
    }
    return @"\"\"";
}

- (BOOL)evaluateJavaScriptString:(NSString *)script result:(nullable NPVariant *)outResult {
    if (outResult) VOID_TO_NPVARIANT(*outResult);
    MFPluginInstance *inst = _instance;
    if (_invalidated || !inst || inst.destroyed || !inst.transport.isConnected) return NO;

    MFPluginLoader *loader = inst.loader;
    MFIPCMessage *reply = nil;

    if (_trampolineStack.count > 0) {
        // We are inside a synchronous Host -> Flash invocation!
        // Bounce the JS eval through the Host prompt trampoline to avoid WKWebView deadlock.
        uint32_t activeCallId = [_trampolineStack.lastObject unsignedIntValue];
        uint32_t evalReqId = [inst.transport nextRequestId];
        [inst.transport sendType:MFMsgTrampolineEval
                       requestId:activeCallId
                            json:@{
                                @"instanceId": inst.instanceId,
                                @"evalReqId": @(evalReqId),
                                @"script": script ?: @""
                            }
                          binary:nil];
        reply = [inst.transport waitForReplyToRequestId:evalReqId
                                          matchingTypes:@[@(MFMsgTrampolineEvalReply)]
                                                timeout:5.0
                                       reentrantHandler:^(MFIPCMessage *incoming) {
            [loader handleIncomingMessage:incoming];
        }];
    } else {
        reply = [inst.transport sendSyncType:MFMsgJSEval
                                        json:@{
                                            @"instanceId": inst.instanceId,
                                            @"script": script ?: @""
                                        }
                                      binary:nil
                                   replyType:MFMsgJSEvalReply
                                     timeout:5.0
                            reentrantHandler:^(MFIPCMessage *incoming) {
            [loader handleIncomingMessage:incoming];
        }];
    }

    if (!reply || ![reply.json[@"ok"] boolValue]) return NO;
    if (outResult) {
        decodeJSONToVariant(reply.json[@"result"], outResult);
    }
    return YES;
}

- (BOOL)hostHasProperty:(NSString *)prop onExpr:(NSString *)expr {
    if ([prop isEqualToString:@"location"] || [prop isEqualToString:@"document"] ||
        [prop isEqualToString:@"top"] || [prop isEqualToString:@"self"] ||
        [prop isEqualToString:@"window"] || [prop isEqualToString:@"parent"] ||
        [prop isEqualToString:@"navigator"] || [prop isEqualToString:@"href"] ||
        [prop isEqualToString:@"URL"] || [prop isEqualToString:@"id"] ||
        [prop isEqualToString:@"name"]) {
        return YES;
    }
    return YES;
}

- (BOOL)hostGetProperty:(NSString *)prop onExpr:(NSString *)expr result:(NPVariant *)result {
    if (result) VOID_TO_NPVARIANT(*result);
    MFPluginInstance *inst = _instance;
    if (_invalidated || !inst || inst.destroyed) return NO;
    NSDictionary *env = inst.envSnapshot ?: @{};

    // Fast-path cached read-only browser properties (avoids IPC roundtrips & deadlocks)
    if ([expr isEqualToString:@"window"] || [expr isEqualToString:@"window.top"] ||
        [expr isEqualToString:@"window.self"] || [expr isEqualToString:@"window.parent"]) {
        if ([prop isEqualToString:@"window"] || [prop isEqualToString:@"self"] ||
            [prop isEqualToString:@"top"] || [prop isEqualToString:@"parent"]) {
            OBJECT_TO_NPVARIANT(createHostProxyObject(self, [NSString stringWithFormat:@"window.%@", prop]), *result);
            return YES;
        }
        if ([prop isEqualToString:@"location"]) {
            OBJECT_TO_NPVARIANT(createHostProxyObject(self, @"window.location"), *result);
            return YES;
        }
        if ([prop isEqualToString:@"document"]) {
            OBJECT_TO_NPVARIANT(createHostProxyObject(self, @"document"), *result);
            return YES;
        }
        if ([prop isEqualToString:@"navigator"]) {
            OBJECT_TO_NPVARIANT(createHostProxyObject(self, @"navigator"), *result);
            return YES;
        }
    }

    if ([expr hasSuffix:@"location"]) {
        NSString *val = env[prop];
        if ([prop isEqualToString:@"href"] && (!val || val.length == 0)) val = inst.pageURL;
        if ([val isKindOfClass:[NSString class]]) {
            setNPVariantString(result, val);
            return YES;
        }
    }

    if ([expr isEqualToString:@"document"]) {
        if ([prop isEqualToString:@"location"]) {
            OBJECT_TO_NPVARIANT(createHostProxyObject(self, @"document.location"), *result);
            return YES;
        }
        if ([prop isEqualToString:@"URL"] || [prop isEqualToString:@"documentURI"]) {
            setNPVariantString(result, env[@"href"] ?: inst.pageURL ?: @"");
            return YES;
        }
        if ([prop isEqualToString:@"domain"]) {
            setNPVariantString(result, env[@"hostname"] ?: @"");
            return YES;
        }
        if ([prop isEqualToString:@"title"]) {
            setNPVariantString(result, env[@"title"] ?: @"");
            return YES;
        }
    }

    if ([expr isEqualToString:@"navigator"] && [prop isEqualToString:@"userAgent"]) {
        setNPVariantString(result, env[@"userAgent"] ?: inst.userAgent ?: @"");
        return YES;
    }

    if ([expr hasPrefix:@"window.__macflashGetEl("]) {
        if ([prop isEqualToString:@"id"] || [prop isEqualToString:@"name"]) {
            setNPVariantString(result, env[@"elementId"] ?: inst.instanceId ?: @"");
            return YES;
        }
    }

    // Dynamic fallback: evaluate `(expr)[prop]` in WKWebView
    NSString *script = [NSString stringWithFormat:@"(function(){ var o = %@; return o ? o[%@] : undefined; })()",
                        expr, [self jsQuotedString:prop]];
    return [self evaluateJavaScriptString:script result:result];
}

- (BOOL)hostSetProperty:(NSString *)prop onExpr:(NSString *)expr value:(const NPVariant *)value {
    NSDictionary *enc = encodeVariantToJSON(value);
    NSData *d = [NSJSONSerialization dataWithJSONObject:enc options:0 error:nil];
    NSString *valJson = [[NSString alloc] initWithData:d encoding:NSUTF8StringEncoding] ?: @"{}";
    NSString *script = [NSString stringWithFormat:@"(function(){ var o = %@; if(o) o[%@] = window.__macflashDecode(%@); })()",
                        expr, [self jsQuotedString:prop], valJson];
    return [self evaluateJavaScriptString:script result:NULL];
}

- (BOOL)hostInvoke:(NSString *)method onExpr:(NSString *)expr args:(const NPVariant *)args count:(uint32_t)count result:(NPVariant *)result {
    if (result) VOID_TO_NPVARIANT(*result);

    // Special-case location.toString() -> href
    if ([expr hasSuffix:@"location"] && [method isEqualToString:@"toString"]) {
        MFPluginInstance *inst = _instance;
        setNPVariantString(result, inst.envSnapshot[@"href"] ?: inst.pageURL ?: @"");
        return YES;
    }

    NSMutableArray *encodedArgs = [NSMutableArray arrayWithCapacity:count];
    for (uint32_t i = 0; i < count; i++) {
        [encodedArgs addObject:encodeVariantToJSON(&args[i])];
    }
    NSData *d = [NSJSONSerialization dataWithJSONObject:encodedArgs options:0 error:nil];
    NSString *argsJson = [[NSString alloc] initWithData:d encoding:NSUTF8StringEncoding] ?: @"[]";
    NSString *script;
    if (method.length == 0) {
        script = [NSString stringWithFormat:@"(function(){ var fn = %@; var a = (%@).map(window.__macflashDecode); return fn.apply(null, a); })()",
                  expr, argsJson];
    } else {
        script = [NSString stringWithFormat:@"(function(){ var o = %@; var a = (%@).map(window.__macflashDecode); return o[%@].apply(o, a); })()",
                  expr, argsJson, [self jsQuotedString:method]];
    }
    return [self evaluateJavaScriptString:script result:result];
}

- (void)handleFlashInvokeMessage:(MFIPCMessage *)msg {
    MFPluginInstance *inst = _instance;
    if (_invalidated || !inst || inst.destroyed) {
        [inst.transport sendType:MFMsgFlashInvokeReply
                       requestId:msg.requestId
                            json:@{@"ok": @NO, @"error": @"Instance destroyed"}
                          binary:nil];
        return;
    }

    NSDictionary *j = msg.json ?: @{};
    NSString *method = j[@"method"] ?: @"";
    NSArray *rawArgs = [j[@"args"] isKindOfClass:[NSArray class]] ? j[@"args"] : @[];

    NPPluginFuncs pf = inst.loader.pluginFuncs;
    NPObject *pluginObj = NULL;
    if (pf.getvalue) {
        pf.getvalue(inst.npp, NPPVpluginScriptableNPObject, &pluginObj);
    }
    if (!pluginObj || !pluginObj->_class || !pluginObj->_class->invoke) {
        if (pluginObj) mf_releaseobject(pluginObj);
        [inst.transport sendType:MFMsgFlashInvokeReply
                       requestId:msg.requestId
                            json:@{@"ok": @NO, @"error": @"No scriptable NPObject"}
                          binary:nil];
        return;
    }

    uint32_t argc = (uint32_t)rawArgs.count;
    NPVariant *npArgs = argc > 0 ? calloc(argc, sizeof(NPVariant)) : NULL;
    for (uint32_t i = 0; i < argc; i++) {
        decodeJSONToVariant(rawArgs[i], &npArgs[i]);
    }

    NPVariant ret;
    VOID_TO_NPVARIANT(ret);
    NPIdentifier mid = mf_getstringidentifier(method.UTF8String);

    [_trampolineStack addObject:@(msg.requestId)];
    bool ok = pluginObj->_class->invoke(pluginObj, mid, npArgs, argc, &ret);
    [_trampolineStack removeLastObject];

    NSDictionary *encodedRet = encodeVariantToJSON(&ret);
    mf_releasevariantvalue(&ret);
    for (uint32_t i = 0; i < argc; i++) {
        mf_releasevariantvalue(&npArgs[i]);
    }
    free(npArgs);
    mf_releaseobject(pluginObj);

    [inst.transport sendType:MFMsgFlashInvokeReply
                   requestId:msg.requestId
                        json:@{@"ok": @(ok), @"result": encodedRet}
                      binary:nil];
}

- (void)handleFlashHasMemberMessage:(MFIPCMessage *)msg {
    MFPluginInstance *inst = _instance;
    if (_invalidated || !inst || inst.destroyed) {
        [inst.transport sendType:MFMsgFlashHasMemberReply
                       requestId:msg.requestId
                            json:@{@"has": @NO}
                          binary:nil];
        return;
    }
    NSString *name = msg.json[@"name"] ?: @"";
    BOOL has = NO;
    NPPluginFuncs pf = inst.loader.pluginFuncs;
    NPObject *pluginObj = NULL;
    if (name.length > 0 && pf.getvalue) {
        pf.getvalue(inst.npp, NPPVpluginScriptableNPObject, &pluginObj);
    }
    if (pluginObj && pluginObj->_class) {
        NPIdentifier nid = mf_getstringidentifier(name.UTF8String);
        if (pluginObj->_class->hasMethod && pluginObj->_class->hasMethod(pluginObj, nid)) {
            has = YES;
        }
    }
    if (pluginObj) mf_releaseobject(pluginObj);
    [inst.transport sendType:MFMsgFlashHasMemberReply
                   requestId:msg.requestId
                        json:@{@"has": @(has)}
                      binary:nil];
}

- (void)invalidate {
    _invalidated = YES;
    if (_windowObj) {
        ((MFHostNPObject *)_windowObj)->bridge = nil;
        mf_releaseobject(_windowObj);
        _windowObj = NULL;
    }
    if (_elementObj) {
        ((MFHostNPObject *)_elementObj)->bridge = nil;
        mf_releaseobject(_elementObj);
        _elementObj = NULL;
    }
}

@end
