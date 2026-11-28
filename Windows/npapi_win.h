#pragma once

#include <stdint.h>
#include <stdbool.h>
#include <windows.h>

#ifdef __cplusplus
extern "C" {
#endif

#define NP_VERSION_MAJOR 0
#define NP_VERSION_MINOR 27

typedef int16_t  NPError;
typedef int16_t  NPReason;
typedef uint8_t  NPBool;
typedef char*    NPMIMEType;
typedef void*    NPRegion;

enum {
    NPERR_NO_ERROR                   = 0,
    NPERR_GENERIC_ERROR              = 1,
    NPERR_INVALID_INSTANCE_ERROR     = 2,
    NPERR_INVALID_FUNCTABLE_ERROR    = 3,
    NPERR_MODULE_LOAD_FAILED_ERROR   = 4,
    NPERR_OUT_OF_MEMORY_ERROR        = 5,
    NPERR_INVALID_PLUGIN_ERROR       = 6,
    NPERR_INVALID_PLUGIN_DIR_ERROR   = 7,
    NPERR_INCOMPATIBLE_VERSION_ERROR = 8,
    NPERR_INVALID_PARAM              = 9,
    NPERR_INVALID_URL                = 10,
    NPERR_FILE_NOT_FOUND             = 11,
    NPERR_NO_DATA                    = 12,
    NPERR_STREAM_NOT_SEEKABLE        = 13
};

#define NP_EMBED      1
#define NP_FULL       2
#define NP_NORMAL     1
#define NP_ASFILEONLY 2
#define NP_ASFILE     3
#define NP_SEEK       4

#define NPRES_DONE        0
#define NPRES_NETWORK_ERR 1
#define NPRES_USER_BREAK  2

typedef struct _NPP {
    void *pdata;
    void *ndata;
} NPP_t;
typedef NPP_t *NPP;

typedef struct _NPSavedData {
    int32_t len;
    void   *buf;
} NPSavedData;

typedef struct _NPRect {
    uint16_t top;
    uint16_t left;
    uint16_t bottom;
    uint16_t right;
} NPRect;

typedef enum {
    NPWindowTypeWindow   = 1,
    NPWindowTypeDrawable = 2
} NPWindowType;

typedef struct _NPWindow {
    void        *window; // HWND in windowed mode on Windows
    int32_t      x;
    int32_t      y;
    uint32_t     width;
    uint32_t     height;
    NPRect       clipRect;
    NPWindowType type;
} NPWindow;

typedef struct _NPStream {
    void       *pdata;
    void       *ndata;
    const char *url;
    uint32_t    end;
    uint32_t    lastmodified;
    void       *notifyData;
    const char *headers;
} NPStream;

typedef struct _NPByteRange {
    int32_t              offset;
    uint32_t             length;
    struct _NPByteRange *next;
} NPByteRange;

typedef struct _NPPrint {
    uint16_t mode;
    union {
        struct { NPBool printOne; void *platformPrint; } fullPrint;
        struct { NPWindow window; void *platformPrint; } embedPrint;
    } print;
} NPPrint;

typedef struct _NPEvent {
    uint16_t event;
    uintptr_t wParam;
    uintptr_t lParam;
} NPEvent;

typedef enum {
    NPPVpluginNameString               = 1,
    NPPVpluginDescriptionString        = 2,
    NPPVpluginWindowBool               = 3,
    NPPVpluginTransparentBool          = 4,
    NPPVpluginScriptableNPObject       = 15,
    NPPVpluginWantsAllNetworkStreams   = 18,
    NPPVpluginCancelSrcStream          = 20
} NPPVariable;

typedef enum {
    NPNVxDisplay                   = 1,
    NPNVxtAppContext               = 2,
    NPNVnetscapeWindow             = 3,
    NPNVjavascriptEnabledBool      = 10,
    NPNVasdEnabledBool             = 11,
    NPNVisOfflineBool              = 12,
    NPNVserviceManager             = 13,
    NPNVSupportsXEmbedBool         = 14,
    NPNVWindowNPObject             = 15,
    NPNVPluginElementNPObject      = 16,
    NPNVSupportsWindowless         = 17,
    NPNVprivateModeBool            = 18,
    NPNVdocumentOrigin             = 22
} NPNVariable;

typedef enum {
    NPNURLVCookie = 501,
    NPNURLVProxy  = 502
} NPNURLVariable;

// NPRuntime types
typedef struct NPObject NPObject;
typedef struct NPClass  NPClass;
typedef char            NPUTF8;
typedef void*           NPIdentifier;

typedef struct _NPString {
    const NPUTF8 *UTF8Characters;
    uint32_t      UTF8Length;
} NPString;

typedef enum {
    NPVariantType_Void   = 0,
    NPVariantType_Null   = 1,
    NPVariantType_Bool   = 2,
    NPVariantType_Int32  = 3,
    NPVariantType_Double = 4,
    NPVariantType_String = 5,
    NPVariantType_Object = 6
} NPVariantType;

typedef struct _NPVariant {
    NPVariantType type;
    union {
        bool      boolValue;
        int32_t   intValue;
        double    doubleValue;
        NPString  stringValue;
        NPObject *objectValue;
    } value;
} NPVariant;

#define VOID_TO_NPVARIANT(_v)       do { (_v).type = NPVariantType_Void; } while (0)
#define NULL_TO_NPVARIANT(_v)       do { (_v).type = NPVariantType_Null; } while (0)
#define BOOLEAN_TO_NPVARIANT(_b,_v) do { (_v).type = NPVariantType_Bool; (_v).value.boolValue = !!(_b); } while (0)
#define INT32_TO_NPVARIANT(_i,_v)   do { (_v).type = NPVariantType_Int32; (_v).value.intValue = (_i); } while (0)
#define DOUBLE_TO_NPVARIANT(_d,_v)  do { (_v).type = NPVariantType_Double; (_v).value.doubleValue = (_d); } while (0)
#define OBJECT_TO_NPVARIANT(_o,_v)  do { (_v).type = NPVariantType_Object; (_v).value.objectValue = (_o); } while (0)

typedef NPObject* (*NPAllocateFunctionPtr)(NPP npp, NPClass *aClass);
typedef void (*NPDeallocateFunctionPtr)(NPObject *npobj);
typedef void (*NPInvalidateFunctionPtr)(NPObject *npobj);
typedef bool (*NPHasMethodFunctionPtr)(NPObject *npobj, NPIdentifier name);
typedef bool (*NPInvokeFunctionPtr)(NPObject *npobj, NPIdentifier name, const NPVariant *args, uint32_t argCount, NPVariant *result);
typedef bool (*NPInvokeDefaultFunctionPtr)(NPObject *npobj, const NPVariant *args, uint32_t argCount, NPVariant *result);
typedef bool (*NPHasPropertyFunctionPtr)(NPObject *npobj, NPIdentifier name);
typedef bool (*NPGetPropertyFunctionPtr)(NPObject *npobj, NPIdentifier name, NPVariant *result);
typedef bool (*NPSetPropertyFunctionPtr)(NPObject *npobj, NPIdentifier name, const NPVariant *value);
typedef bool (*NPRemovePropertyFunctionPtr)(NPObject *npobj, NPIdentifier name);
typedef bool (*NPEnumerationFunctionPtr)(NPObject *npobj, NPIdentifier **value, uint32_t *count);
typedef bool (*NPConstructFunctionPtr)(NPObject *npobj, const NPVariant *args, uint32_t argCount, NPVariant *result);

#define NP_CLASS_STRUCT_VERSION 3

struct NPClass {
    uint32_t                    structVersion;
    NPAllocateFunctionPtr       allocate;
    NPDeallocateFunctionPtr     deallocate;
    NPInvalidateFunctionPtr     invalidate;
    NPHasMethodFunctionPtr      hasMethod;
    NPInvokeFunctionPtr         invoke;
    NPInvokeDefaultFunctionPtr  invokeDefault;
    NPHasPropertyFunctionPtr    hasProperty;
    NPGetPropertyFunctionPtr    getProperty;
    NPSetPropertyFunctionPtr    setProperty;
    NPRemovePropertyFunctionPtr removeProperty;
    NPEnumerationFunctionPtr    enumerate;
    NPConstructFunctionPtr      construct;
};

struct NPObject {
    NPClass  *_class;
    uint32_t  referenceCount;
};

// Plugin & Browser function tables (standard x64 Windows NPAPI layout)
typedef NPError (*NPP_NewProcPtr)(NPMIMEType pluginType, NPP instance, uint16_t mode, int16_t argc, char *argn[], char *argv[], NPSavedData *saved);
typedef NPError (*NPP_DestroyProcPtr)(NPP instance, NPSavedData **save);
typedef NPError (*NPP_SetWindowProcPtr)(NPP instance, NPWindow *window);
typedef NPError (*NPP_NewStreamProcPtr)(NPP instance, NPMIMEType type, NPStream *stream, NPBool seekable, uint16_t *stype);
typedef NPError (*NPP_DestroyStreamProcPtr)(NPP instance, NPStream *stream, NPReason reason);
typedef void    (*NPP_StreamAsFileProcPtr)(NPP instance, NPStream *stream, const char *fname);
typedef int32_t (*NPP_WriteReadyProcPtr)(NPP instance, NPStream *stream);
typedef int32_t (*NPP_WriteProcPtr)(NPP instance, NPStream *stream, int32_t offset, int32_t len, void *buffer);
typedef void    (*NPP_PrintProcPtr)(NPP instance, NPPrint *platformPrint);
typedef int16_t (*NPP_HandleEventProcPtr)(NPP instance, void *event);
typedef void    (*NPP_URLNotifyProcPtr)(NPP instance, const char *url, NPReason reason, void *notifyData);
typedef NPError (*NPP_GetValueProcPtr)(NPP instance, NPPVariable variable, void *ret_value);
typedef NPError (*NPP_SetValueProcPtr)(NPP instance, NPNVariable variable, void *value);
typedef NPBool  (*NPP_GotFocusProcPtr)(NPP instance, void *direction);
typedef void    (*NPP_LostFocusProcPtr)(NPP instance);
typedef void    (*NPP_URLRedirectNotifyProcPtr)(NPP instance, const char *url, int32_t status, void *notifyData);
typedef NPError (*NPP_ClearSiteDataProcPtr)(const char *site, uint64_t flags, uint64_t maxAge);
typedef char ** (*NPP_GetSitesWithDataProcPtr)(void);
typedef void    (*NPP_DidCompositeProcPtr)(NPP instance);

typedef struct _NPPluginFuncs {
    uint16_t                     size;
    uint16_t                     version;
    NPP_NewProcPtr               newp;
    NPP_DestroyProcPtr           destroy;
    NPP_SetWindowProcPtr         setwindow;
    NPP_NewStreamProcPtr         newstream;
    NPP_DestroyStreamProcPtr     destroystream;
    NPP_StreamAsFileProcPtr      asfile;
    NPP_WriteReadyProcPtr        writeready;
    NPP_WriteProcPtr             write;
    NPP_PrintProcPtr             print;
    NPP_HandleEventProcPtr       event;
    NPP_URLNotifyProcPtr         urlnotify;
    void                        *javaClass;
    NPP_GetValueProcPtr          getvalue;
    NPP_SetValueProcPtr          setvalue;
    NPP_GotFocusProcPtr          gotfocus;
    NPP_LostFocusProcPtr         lostfocus;
    NPP_URLRedirectNotifyProcPtr urlredirectnotify;
    NPP_ClearSiteDataProcPtr     clearsitedata;
    NPP_GetSitesWithDataProcPtr  getsiteswithdata;
    NPP_DidCompositeProcPtr      didcomposite;
} NPPluginFuncs;

typedef NPError (*NPN_GetURLProcPtr)(NPP instance, const char *url, const char *target);
typedef NPError (*NPN_PostURLProcPtr)(NPP instance, const char *url, const char *target, uint32_t len, const char *buf, NPBool file);
typedef NPError (*NPN_RequestReadProcPtr)(NPStream *stream, NPByteRange *rangeList);
typedef NPError (*NPN_NewStreamProcPtr)(NPP instance, NPMIMEType type, const char *target, NPStream **stream);
typedef int32_t (*NPN_WriteProcPtr)(NPP instance, NPStream *stream, int32_t len, void *buffer);
typedef NPError (*NPN_DestroyStreamProcPtr)(NPP instance, NPStream *stream, NPReason reason);
typedef void    (*NPN_StatusProcPtr)(NPP instance, const char *message);
typedef const char *(*NPN_UserAgentProcPtr)(NPP instance);
typedef void   *(*NPN_MemAllocProcPtr)(uint32_t size);
typedef void    (*NPN_MemFreeProcPtr)(void *ptr);
typedef uint32_t (*NPN_MemFlushProcPtr)(uint32_t size);
typedef void    (*NPN_ReloadPluginsProcPtr)(NPBool reloadPages);
typedef void   *(*NPN_GetJavaEnvProcPtr)(void);
typedef void   *(*NPN_GetJavaPeerProcPtr)(NPP instance);
typedef NPError (*NPN_GetURLNotifyProcPtr)(NPP instance, const char *url, const char *target, void *notifyData);
typedef NPError (*NPN_PostURLNotifyProcPtr)(NPP instance, const char *url, const char *target, uint32_t len, const char *buf, NPBool file, void *notifyData);
typedef NPError (*NPN_GetValueProcPtr)(NPP instance, NPNVariable variable, void *ret_value);
typedef NPError (*NPN_SetValueProcPtr)(NPP instance, NPPVariable variable, void *value);
typedef void    (*NPN_InvalidateRectProcPtr)(NPP instance, NPRect *invalidRect);
typedef void    (*NPN_InvalidateRegionProcPtr)(NPP instance, NPRegion invalidRegion);
typedef void    (*NPN_ForceRedrawProcPtr)(NPP instance);
typedef NPIdentifier (*NPN_GetStringIdentifierProcPtr)(const NPUTF8 *name);
typedef void    (*NPN_GetStringIdentifiersProcPtr)(const NPUTF8 **names, int32_t nameCount, NPIdentifier *identifiers);
typedef NPIdentifier (*NPN_GetIntIdentifierProcPtr)(int32_t intid);
typedef bool    (*NPN_IdentifierIsStringProcPtr)(NPIdentifier identifier);
typedef NPUTF8 *(*NPN_UTF8FromIdentifierProcPtr)(NPIdentifier identifier);
typedef int32_t (*NPN_IntFromIdentifierProcPtr)(NPIdentifier identifier);
typedef NPObject *(*NPN_CreateObjectProcPtr)(NPP npp, NPClass *aClass);
typedef NPObject *(*NPN_RetainObjectProcPtr)(NPObject *npobj);
typedef void    (*NPN_ReleaseObjectProcPtr)(NPObject *npobj);
typedef bool    (*NPN_InvokeProcPtr)(NPP npp, NPObject *npobj, NPIdentifier methodName, const NPVariant *args, uint32_t argCount, NPVariant *result);
typedef bool    (*NPN_InvokeDefaultProcPtr)(NPP npp, NPObject *npobj, const NPVariant *args, uint32_t argCount, NPVariant *result);
typedef bool    (*NPN_EvaluateProcPtr)(NPP npp, NPObject *npobj, NPString *script, NPVariant *result);
typedef bool    (*NPN_GetPropertyProcPtr)(NPP npp, NPObject *npobj, NPIdentifier propertyName, NPVariant *result);
typedef bool    (*NPN_SetPropertyProcPtr)(NPP npp, NPObject *npobj, NPIdentifier propertyName, const NPVariant *value);
typedef bool    (*NPN_RemovePropertyProcPtr)(NPP npp, NPObject *npobj, NPIdentifier propertyName);
typedef bool    (*NPN_HasPropertyProcPtr)(NPP npp, NPObject *npobj, NPIdentifier propertyName);
typedef bool    (*NPN_HasMethodProcPtr)(NPP npp, NPObject *npobj, NPIdentifier methodName);
typedef void    (*NPN_ReleaseVariantValueProcPtr)(NPVariant *variant);
typedef void    (*NPN_SetExceptionProcPtr)(NPObject *npobj, const NPUTF8 *message);
typedef void    (*NPN_PushPopupsEnabledStateProcPtr)(NPP npp, NPBool enabled);
typedef void    (*NPN_PopPopupsEnabledStateProcPtr)(NPP npp);
typedef bool    (*NPN_EnumerateProcPtr)(NPP npp, NPObject *npobj, NPIdentifier **identifier, uint32_t *count);
typedef void    (*NPN_PluginThreadAsyncCallProcPtr)(NPP instance, void (*func)(void *), void *userData);
typedef bool    (*NPN_ConstructProcPtr)(NPP npp, NPObject *npobj, const NPVariant *args, uint32_t argCount, NPVariant *result);
typedef NPError (*NPN_GetValueForURLProcPtr)(NPP npp, NPNURLVariable variable, const char *url, char **value, uint32_t *len);
typedef NPError (*NPN_SetValueForURLProcPtr)(NPP npp, NPNURLVariable variable, const char *url, const char *value, uint32_t len);
typedef NPError (*NPN_GetAuthenticationInfoProcPtr)(NPP npp, const char *protocol, const char *host, int32_t port, const char *scheme, const char *realm, char **username, uint32_t *ulen, char **password, uint32_t *plen);
typedef uint32_t (*NPN_ScheduleTimerProcPtr)(NPP instance, uint32_t interval, NPBool repeat, void (*timerFunc)(NPP npp, uint32_t timerID));
typedef void    (*NPN_UnscheduleTimerProcPtr)(NPP instance, uint32_t timerID);
typedef NPError (*NPN_PopUpContextMenuProcPtr)(NPP instance, void *menu);
typedef NPBool  (*NPN_ConvertPointProcPtr)(NPP instance, double sourceX, double sourceY, int sourceSpace, double *destX, double *destY, int destSpace);
typedef NPBool  (*NPN_HandleEventProcPtr)(NPP instance, void *event, NPBool handled);
typedef NPBool  (*NPN_UnfocusInstanceProcPtr)(NPP instance, uint32_t direction);
typedef void    (*NPN_URLRedirectResponseProcPtr)(NPP instance, void *notifyData, NPBool allow);
typedef NPError (*NPN_InitAsyncSurfaceProcPtr)(NPP instance, void *size, uint32_t format, void *initData, void *surface);
typedef NPError (*NPN_FinalizeAsyncSurfaceProcPtr)(NPP instance, void *surface);
typedef void    (*NPN_SetCurrentAsyncSurfaceProcPtr)(NPP instance, void *surface, NPRect *changed);

typedef struct _NPNetscapeFuncs {
    uint16_t size;
    uint16_t version;
    NPN_GetURLProcPtr                  geturl;
    NPN_PostURLProcPtr                 posturl;
    NPN_RequestReadProcPtr             requestread;
    NPN_NewStreamProcPtr               newstream;
    NPN_WriteProcPtr                   write;
    NPN_DestroyStreamProcPtr           destroystream;
    NPN_StatusProcPtr                  status;
    NPN_UserAgentProcPtr               uagent;
    NPN_MemAllocProcPtr                memalloc;
    NPN_MemFreeProcPtr                 memfree;
    NPN_MemFlushProcPtr                memflush;
    NPN_ReloadPluginsProcPtr           reloadplugins;
    NPN_GetJavaEnvProcPtr              getJavaEnv;
    NPN_GetJavaPeerProcPtr             getJavaPeer;
    NPN_GetURLNotifyProcPtr            geturlnotify;
    NPN_PostURLNotifyProcPtr           posturlnotify;
    NPN_GetValueProcPtr                getvalue;
    NPN_SetValueProcPtr                setvalue;
    NPN_InvalidateRectProcPtr          invalidaterect;
    NPN_InvalidateRegionProcPtr        invalidateregion;
    NPN_ForceRedrawProcPtr             forceredraw;
    NPN_GetStringIdentifierProcPtr     getstringidentifier;
    NPN_GetStringIdentifiersProcPtr    getstringidentifiers;
    NPN_GetIntIdentifierProcPtr        getintidentifier;
    NPN_IdentifierIsStringProcPtr      identifierisstring;
    NPN_UTF8FromIdentifierProcPtr      utf8fromidentifier;
    NPN_IntFromIdentifierProcPtr       intfromidentifier;
    NPN_CreateObjectProcPtr            createobject;
    NPN_RetainObjectProcPtr            retainobject;
    NPN_ReleaseObjectProcPtr           releaseobject;
    NPN_InvokeProcPtr                  invoke;
    NPN_InvokeDefaultProcPtr           invokeDefault;
    NPN_EvaluateProcPtr                evaluate;
    NPN_GetPropertyProcPtr             getproperty;
    NPN_SetPropertyProcPtr             setproperty;
    NPN_RemovePropertyProcPtr          removeproperty;
    NPN_HasPropertyProcPtr             hasproperty;
    NPN_HasMethodProcPtr               hasmethod;
    NPN_ReleaseVariantValueProcPtr     releasevariantvalue;
    NPN_SetExceptionProcPtr            setexception;
    NPN_PushPopupsEnabledStateProcPtr  pushpopupsenabledstate;
    NPN_PopPopupsEnabledStateProcPtr   poppopupsenabledstate;
    NPN_EnumerateProcPtr               enumerate;
    NPN_PluginThreadAsyncCallProcPtr   pluginthreadasynccall;
    NPN_ConstructProcPtr               construct;
    NPN_GetValueForURLProcPtr          getvalueforurl;
    NPN_SetValueForURLProcPtr          setvalueforurl;
    NPN_GetAuthenticationInfoProcPtr   getauthenticationinfo;
    NPN_ScheduleTimerProcPtr           scheduletimer;
    NPN_UnscheduleTimerProcPtr         unscheduletimer;
    NPN_PopUpContextMenuProcPtr        popupcontextmenu;
    NPN_ConvertPointProcPtr            convertpoint;
    NPN_HandleEventProcPtr             handleevent;
    NPN_UnfocusInstanceProcPtr         unfocusinstance;
    NPN_URLRedirectResponseProcPtr     urlredirectresponse;
    NPN_InitAsyncSurfaceProcPtr        initasyncsurface;
    NPN_FinalizeAsyncSurfaceProcPtr    finalizeasyncsurface;
    NPN_SetCurrentAsyncSurfaceProcPtr  setcurrentasyncsurface;
} NPNetscapeFuncs;

typedef NPError (WINAPI *NP_InitializeFunc)(NPNetscapeFuncs *bFuncs);
typedef NPError (WINAPI *NP_GetEntryPointsFunc)(NPPluginFuncs *pFuncs);
typedef NPError (WINAPI *NP_ShutdownFunc)(void);

#ifdef __cplusplus
}
#endif
