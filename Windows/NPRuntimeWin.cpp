#include "NPRuntimeWin.h"
#include "PluginHost.h"
#include <algorithm>
#include <mutex>
#include <unordered_map>
#include <cstring>
#include <cstdlib>

namespace tfb {

struct IdentEntry {
    bool isString;
    int32_t intVal;
    std::string strVal;
};

static std::mutex gIdentMu;
static std::unordered_map<std::string, IdentEntry *> gStrIdents;
static std::unordered_map<int32_t, IdentEntry *> gIntIdents;

NPIdentifier NPRuntimeWin::getStringIdent(const char *name) {
    if (!name) return nullptr;
    std::lock_guard<std::mutex> lk(gIdentMu);
    auto it = gStrIdents.find(name);
    if (it != gStrIdents.end()) return it->second;
    auto *e = new IdentEntry{true, 0, name};
    gStrIdents[e->strVal] = e;
    return e;
}

NPIdentifier NPRuntimeWin::getIntIdent(int32_t id) {
    std::lock_guard<std::mutex> lk(gIdentMu);
    auto it = gIntIdents.find(id);
    if (it != gIntIdents.end()) return it->second;
    auto *e = new IdentEntry{false, id, ""};
    gIntIdents[id] = e;
    return e;
}

std::string NPRuntimeWin::identToString(NPIdentifier ident) {
    if (!ident) return "";
    auto *e = static_cast<IdentEntry *>(ident);
    return e->isString ? e->strVal : std::to_string(e->intVal);
}

static void win_getstringidentifiers(const NPUTF8 **names, int32_t count, NPIdentifier *out) {
    for (int32_t i = 0; i < count; i++) out[i] = NPRuntimeWin::getStringIdent(names[i]);
}

static bool win_identifierisstring(NPIdentifier ident) {
    return ident && static_cast<IdentEntry *>(ident)->isString;
}

static NPUTF8 *win_utf8fromidentifier(NPIdentifier ident) {
    if (!ident) return nullptr;
    auto *e = static_cast<IdentEntry *>(ident);
    if (!e->isString) return nullptr;
    char *copy = (char *)std::malloc(e->strVal.size() + 1);
    if (copy) std::memcpy(copy, e->strVal.c_str(), e->strVal.size() + 1);
    return copy;
}

static int32_t win_intfromidentifier(NPIdentifier ident) {
    if (!ident) return 0;
    auto *e = static_cast<IdentEntry *>(ident);
    return e->isString ? 0 : e->intVal;
}

NPObject *NPRuntimeWin::createObject(NPP npp, NPClass *aClass) {
    if (!aClass) return nullptr;
    NPObject *obj = aClass->allocate ? aClass->allocate(npp, aClass) : (NPObject *)std::calloc(1, sizeof(NPObject));
    if (obj) {
        obj->_class = aClass;
        obj->referenceCount = 1;
    }
    return obj;
}

NPObject *NPRuntimeWin::retainObject(NPObject *obj) {
    if (obj) obj->referenceCount++;
    return obj;
}

void NPRuntimeWin::releaseObject(NPObject *obj) {
    if (!obj) return;
    if (obj->referenceCount > 0) obj->referenceCount--;
    if (obj->referenceCount == 0) {
        if (obj->_class && obj->_class->deallocate) obj->_class->deallocate(obj);
        else std::free(obj);
    }
}

void NPRuntimeWin::releaseVariantValue(NPVariant *v) {
    if (!v) return;
    if (v->type == NPVariantType_String) {
        if (v->value.stringValue.UTF8Characters) {
            std::free((void *)v->value.stringValue.UTF8Characters);
            v->value.stringValue.UTF8Characters = nullptr;
            v->value.stringValue.UTF8Length = 0;
        }
    } else if (v->type == NPVariantType_Object) {
        if (v->value.objectValue) {
            releaseObject(v->value.objectValue);
            v->value.objectValue = nullptr;
        }
    }
    v->type = NPVariantType_Void;
}

void NPRuntimeWin::setVariantString(NPVariant *v, const std::string &str) {
    if (!v) return;
    char *buf = (char *)std::malloc(str.size() + 1);
    if (!str.empty()) std::memcpy(buf, str.data(), str.size());
    buf[str.size()] = '\0';
    v->type = NPVariantType_String;
    v->value.stringValue.UTF8Characters = buf;
    v->value.stringValue.UTF8Length = (uint32_t)str.size();
}

JsonValue NPRuntimeWin::encodeVariant(const NPVariant *v) {
    JsonValue j = JsonValue::makeObject();
    if (!v) { j.obj["t"] = JsonValue::makeString("void"); return j; }
    switch (v->type) {
        case NPVariantType_Void:   j.obj["t"] = JsonValue::makeString("void"); break;
        case NPVariantType_Null:   j.obj["t"] = JsonValue::makeString("null"); break;
        case NPVariantType_Bool:
            j.obj["t"] = JsonValue::makeString("bool");
            j.obj["v"] = JsonValue::makeBool(v->value.boolValue);
            break;
        case NPVariantType_Int32:
            j.obj["t"] = JsonValue::makeString("int");
            j.obj["v"] = JsonValue::makeNumber((double)v->value.intValue);
            break;
        case NPVariantType_Double:
            j.obj["t"] = JsonValue::makeString("double");
            j.obj["v"] = JsonValue::makeNumber(v->value.doubleValue);
            break;
        case NPVariantType_String: {
            std::string s;
            if (v->value.stringValue.UTF8Characters && v->value.stringValue.UTF8Length > 0) {
                s.assign(v->value.stringValue.UTF8Characters, v->value.stringValue.UTF8Length);
            }
            j.obj["t"] = JsonValue::makeString("string");
            j.obj["v"] = JsonValue::makeString(s);
            break;
        }
        case NPVariantType_Object:
            j.obj["t"] = JsonValue::makeString("object");
            break;
    }
    return j;
}

void NPRuntimeWin::decodeVariant(const JsonValue &j, NPVariant *out) {
    if (!out) return;
    VOID_TO_NPVARIANT(*out);
    if (j.type != JsonValue::Object) return;
    std::string t = j.getString("t");
    if (t == "null") {
        NULL_TO_NPVARIANT(*out);
    } else if (t == "bool") {
        BOOLEAN_TO_NPVARIANT(j.getBool("v"), *out);
    } else if (t == "int") {
        INT32_TO_NPVARIANT((int32_t)j.getNumber("v"), *out);
    } else if (t == "double") {
        DOUBLE_TO_NPVARIANT(j.getNumber("v"), *out);
    } else if (t == "string") {
        setVariantString(out, j.getString("v"));
    }
}

struct HostProxyObj {
    NPObject header;
    PluginInstanceWin *inst;
    char *jsExpr;
};

static NPObject *hp_alloc(NPP, NPClass *) { return (NPObject *)std::calloc(1, sizeof(HostProxyObj)); }
static void hp_dealloc(NPObject *o) {
    auto *h = reinterpret_cast<HostProxyObj *>(o);
    if (h->inst) {
        auto &v = h->inst->hostProxies;
        v.erase(std::remove(v.begin(), v.end(), o), v.end());
        h->inst = nullptr;
    }
    if (h->jsExpr) std::free(h->jsExpr);
    std::free(h);
}
static bool hp_hasMethod(NPObject *, NPIdentifier) { return true; }
static bool hp_hasProp(NPObject *, NPIdentifier) { return true; }

static bool hp_getProp(NPObject *o, NPIdentifier name, NPVariant *result) {
    if (result) VOID_TO_NPVARIANT(*result);
    auto *h = reinterpret_cast<HostProxyObj *>(o);
    if (!h->inst || h->inst->destroyed || h->inst->pendingDestroy) return false;
    return PluginHost::shared().hostGetProperty(h->inst, h->jsExpr ? h->jsExpr : "window",
                                                NPRuntimeWin::identToString(name), result);
}

static bool hp_setProp(NPObject *o, NPIdentifier name, const NPVariant *val) {
    auto *h = reinterpret_cast<HostProxyObj *>(o);
    if (!h->inst || h->inst->destroyed || h->inst->pendingDestroy) return false;
    return PluginHost::shared().hostSetProperty(h->inst, h->jsExpr ? h->jsExpr : "window",
                                                NPRuntimeWin::identToString(name), val);
}

static bool hp_invoke(NPObject *o, NPIdentifier name, const NPVariant *args, uint32_t argc, NPVariant *result) {
    if (result) VOID_TO_NPVARIANT(*result);
    auto *h = reinterpret_cast<HostProxyObj *>(o);
    if (!h->inst || h->inst->destroyed || h->inst->pendingDestroy) return false;
    return PluginHost::shared().hostInvoke(h->inst, h->jsExpr ? h->jsExpr : "window",
                                           NPRuntimeWin::identToString(name), args, argc, result);
}

static bool hp_invokeDefault(NPObject *o, const NPVariant *args, uint32_t argc, NPVariant *result) {
    return hp_invoke(o, NPRuntimeWin::getStringIdent(""), args, argc, result);
}

static NPClass gHostProxyClass = {
    NP_CLASS_STRUCT_VERSION,
    hp_alloc, hp_dealloc, nullptr,
    hp_hasMethod, hp_invoke, hp_invokeDefault,
    hp_hasProp, hp_getProp, hp_setProp,
    nullptr, nullptr, nullptr
};

NPObject *NPRuntimeWin::createHostProxy(PluginInstanceWin *inst, const std::string &jsExpr) {
    auto *obj = reinterpret_cast<HostProxyObj *>(createObject(nullptr, &gHostProxyClass));
    obj->inst = inst;
    obj->jsExpr = (char *)std::malloc(jsExpr.size() + 1);
    std::memcpy(obj->jsExpr, jsExpr.c_str(), jsExpr.size() + 1);
    if (inst) inst->hostProxies.push_back(&obj->header);
    return &obj->header;
}

void NPRuntimeWin::invalidateHostProxy(NPObject *obj) {
    if (!obj) return;
    reinterpret_cast<HostProxyObj *>(obj)->inst = nullptr;
}

static bool win_invoke(NPP, NPObject *o, NPIdentifier m, const NPVariant *a, uint32_t c, NPVariant *r) {
    return (o && o->_class && o->_class->invoke) ? o->_class->invoke(o, m, a, c, r) : false;
}
static bool win_invokeDefault(NPP, NPObject *o, const NPVariant *a, uint32_t c, NPVariant *r) {
    return (o && o->_class && o->_class->invokeDefault) ? o->_class->invokeDefault(o, a, c, r) : false;
}
static bool win_evaluate(NPP npp, NPObject *, NPString *script, NPVariant *result) {
    if (result) VOID_TO_NPVARIANT(*result);
    if (!npp || !npp->ndata || !script || !script->UTF8Characters) return false;
    auto *inst = static_cast<PluginInstanceWin *>(npp->ndata);
    std::string js(script->UTF8Characters, script->UTF8Length);
    return PluginHost::shared().evaluateJS(inst, js, result);
}
static bool win_getprop(NPP, NPObject *o, NPIdentifier p, NPVariant *r) {
    if (r) VOID_TO_NPVARIANT(*r);
    return (o && o->_class && o->_class->getProperty) ? o->_class->getProperty(o, p, r) : false;
}
static bool win_setprop(NPP, NPObject *o, NPIdentifier p, const NPVariant *v) {
    return (o && o->_class && o->_class->setProperty) ? o->_class->setProperty(o, p, v) : false;
}
static bool win_remprop(NPP, NPObject *o, NPIdentifier p) {
    return (o && o->_class && o->_class->removeProperty) ? o->_class->removeProperty(o, p) : false;
}
static bool win_hasprop(NPP, NPObject *o, NPIdentifier p) {
    return (o && o->_class && o->_class->hasProperty) ? o->_class->hasProperty(o, p) : false;
}
static bool win_hasmethod(NPP, NPObject *o, NPIdentifier m) {
    return (o && o->_class && o->_class->hasMethod) ? o->_class->hasMethod(o, m) : false;
}
static void win_setexc(NPObject *, const NPUTF8 *msg) {
    if (msg && std::getenv("MACFLASH_DEBUG")) std::fprintf(stderr, "[WinNPAPI][EXC] %s\n", msg);
}
static bool win_enumerate(NPP, NPObject *o, NPIdentifier **ids, uint32_t *cnt) {
    if (o && o->_class && o->_class->enumerate) return o->_class->enumerate(o, ids, cnt);
    if (ids) *ids = nullptr;
    if (cnt) *cnt = 0;
    return false;
}
static bool win_construct(NPP, NPObject *o, const NPVariant *a, uint32_t c, NPVariant *r) {
    return (o && o->_class && o->_class->construct) ? o->_class->construct(o, a, c, r) : false;
}

void NPRuntimeWin::populateNetscapeFuncs(NPNetscapeFuncs *f) {
    f->getstringidentifier = NPRuntimeWin::getStringIdent;
    f->getstringidentifiers = win_getstringidentifiers;
    f->getintidentifier = NPRuntimeWin::getIntIdent;
    f->identifierisstring = win_identifierisstring;
    f->utf8fromidentifier = win_utf8fromidentifier;
    f->intfromidentifier = win_intfromidentifier;
    f->createobject = NPRuntimeWin::createObject;
    f->retainobject = NPRuntimeWin::retainObject;
    f->releaseobject = NPRuntimeWin::releaseObject;
    f->invoke = win_invoke;
    f->invokeDefault = win_invokeDefault;
    f->evaluate = win_evaluate;
    f->getproperty = win_getprop;
    f->setproperty = win_setprop;
    f->removeproperty = win_remprop;
    f->hasproperty = win_hasprop;
    f->hasmethod = win_hasmethod;
    f->releasevariantvalue = NPRuntimeWin::releaseVariantValue;
    f->setexception = win_setexc;
    f->enumerate = win_enumerate;
    f->construct = win_construct;
}

} // namespace tfb
