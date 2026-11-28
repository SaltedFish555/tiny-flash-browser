#pragma once

#include "npapi_win.h"
#include "SimpleJson.h"
#include <string>
#include <functional>

namespace tfb {

struct PluginInstanceWin;

class NPRuntimeWin {
public:
    static void populateNetscapeFuncs(NPNetscapeFuncs *funcs);

    static NPIdentifier getStringIdent(const char *name);
    static NPIdentifier getIntIdent(int32_t id);
    static std::string identToString(NPIdentifier ident);

    static NPObject *createObject(NPP npp, NPClass *aClass);
    static NPObject *retainObject(NPObject *obj);
    static void releaseObject(NPObject *obj);
    static void releaseVariantValue(NPVariant *v);

    static void setVariantString(NPVariant *v, const std::string &str);
    static JsonValue encodeVariant(const NPVariant *v);
    static void decodeVariant(const JsonValue &j, NPVariant *out);

    static NPObject *createHostProxy(PluginInstanceWin *inst, const std::string &jsExpr);
    static void invalidateHostProxy(NPObject *obj);
};

} // namespace tfb
