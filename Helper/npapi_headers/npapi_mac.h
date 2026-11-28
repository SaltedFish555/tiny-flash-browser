#ifndef MACFLASH_NPAPI_MAC_H
#define MACFLASH_NPAPI_MAC_H

#include <stdint.h>
#include <stdbool.h>
#include <CoreGraphics/CoreGraphics.h>

#ifdef __cplusplus
extern "C" {
#endif

// NPAPI version constants
#define NP_VERSION_MAJOR 0
#define NP_VERSION_MINOR 27

typedef int16_t  NPError;
typedef int16_t  NPReason;
typedef uint8_t  NPBool;
typedef char*    NPMIMEType;
typedef void*    NPRegion;

// Error codes
enum {
    NPERR_NO_ERROR                      = 0,
    NPERR_GENERIC_ERROR                 = 1,
    NPERR_INVALID_INSTANCE_ERROR        = 2,
    NPERR_INVALID_FUNCTABLE_ERROR       = 3,
    NPERR_MODULE_LOAD_FAILED_ERROR      = 4,
    NPERR_OUT_OF_MEMORY_ERROR           = 5,
    NPERR_INVALID_PLUGIN_ERROR          = 6,
    NPERR_INVALID_PLUGIN_DIR_ERROR      = 7,
    NPERR_INCOMPATIBLE_VERSION_ERROR    = 8,
    NPERR_INVALID_PARAM                 = 9,
    NPERR_INVALID_URL                   = 10,
    NPERR_FILE_NOT_FOUND                = 11,
    NPERR_NO_DATA                       = 12,
    NPERR_STREAM_NOT_SEEKABLE           = 13
};

// Plugin modes
#define NP_EMBED 1
#define NP_FULL  2

// Stream modes
#define NP_NORMAL     1
#define NP_ASFILEONLY 2
#define NP_ASFILE     3
#define NP_SEEK       4

// Reasons for NPP_DestroyStream / NPP_URLNotify
#define NPRES_DONE           0
#define NPRES_NETWORK_ERR    1
#define NPRES_USER_BREAK     2

typedef struct _NPP {
    void *pdata;
    void *ndata;
} NPP_t;
typedef NPP_t *NPP;

typedef struct _NPSavedData {
    int32_t len;
    void *buf;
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

// 64-bit macOS NPWindow (no ws_info field under XP_MACOSX)
typedef struct _NPWindow {
    void        *window;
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
        struct {
            NPBool printOne;
            void  *platformPrint;
        } fullPrint;
        struct {
            NPWindow window;
            void    *platformPrint;
        } embedPrint;
    } print;
} NPPrint;

// macOS Drawing & Event Models (verified against FlashPlayer-10.6 v32.0.0.371)
typedef enum {
    NPDrawingModelQuickDraw                  = 0,
    NPDrawingModelCoreGraphics               = 1,
    NPDrawingModelCoreAnimation              = 2,
    NPDrawingModelInvalidatingCoreAnimation  = 3
} NPDrawingModel;

typedef enum {
    NPEventModelCarbon = 0,
    NPEventModelCocoa  = 1
} NPEventModel;

// NPPVariable (plugin queries & host setvalue)
typedef enum {
    NPPVpluginNameString                 = 1,
    NPPVpluginDescriptionString          = 2,
    NPPVpluginWindowBool                 = 3,
    NPPVpluginTransparentBool            = 4,
    NPPVjavaClass                        = 5,
    NPPVpluginWindowSize                 = 6,
    NPPVpluginTimerInterval              = 7,
    NPPVpluginScriptableInstance         = 10,
    NPPVpluginScriptableIID              = 11,
    NPPVjavascriptPushCallerBool         = 12,
    NPPVpluginKeepLibraryInMemory        = 13,
    NPPVpluginNeedsXEmbed                = 14,
    NPPVpluginScriptableNPObject         = 15,
    NPPVformValue                        = 16,
    NPPVpluginUrlRequestsDisplayedBool   = 17,
    NPPVpluginWantsAllNetworkStreams     = 18,
    NPPVpluginNativeAccessibleAtkPlugId  = 19,
    NPPVpluginCancelSrcStream            = 20,
    NPPVsupportsAdvancedKeyHandling      = 21,
    NPPVpluginUsesDOMForCursorBool       = 22,
    NPPVpluginDrawingModel               = 1000,
    NPPVpluginEventModel                 = 1001,
    NPPVpluginCoreAnimationLayer         = 1003
} NPPVariable;

// NPNVariable (browser queries via NPN_GetValue)
typedef enum {
    NPNVxDisplay                             = 1,
    NPNVxtAppContext                         = 2,
    NPNVnetscapeWindow                       = 3,
    NPNVjavascriptEnabledBool                = 10,
    NPNVasdEnabledBool                       = 11,
    NPNVisOfflineBool                        = 12,
    NPNVserviceManager                       = 13,
    NPNVSupportsXEmbedBool                   = 14,
    NPNVWindowNPObject                       = 15,
    NPNVPluginElementNPObject                = 16,
    NPNVSupportsWindowless                   = 17,
    NPNVprivateModeBool                      = 18,
    NPNVdocumentOrigin                       = 22,

    NPNVpluginDrawingModel                   = 1000,
    NPNVsupportsCoreGraphicsBool             = 2000,
    NPNVsupportsOpenGLBool                   = 2001,
    NPNVsupportsCoreAnimationBool            = 2002,
    NPNVsupportsInvalidatingCoreAnimationBool = 2003,
    NPNVsupportsCompositingCoreAnimationBool = 2004,
    NPNVsupportsCarbonBool                   = 3000,
    NPNVsupportsCocoaBool                    = 3001,
    NPNVsupportsUpdatedCocoaTextInputBool    = 4000
} NPNVariable;

typedef enum {
    NPCoordinateSpacePlugin = 1,
    NPCoordinateSpaceWindow = 2,
    NPCoordinateSpaceFlippedWindow = 3,
    NPCoordinateSpaceScreen = 4,
    NPCoordinateSpaceFlippedScreen = 5
} NPCoordinateSpace;

typedef enum {
    NPNURLVCookie = 501,
    NPNURLVProxy  = 502
} NPNURLVariable;

// Cocoa Event Model
typedef enum {
    NPCocoaEventDrawRect = 1,
    NPCocoaEventMouseDown,
    NPCocoaEventMouseUp,
    NPCocoaEventMouseMoved,
    NPCocoaEventMouseEntered,
    NPCocoaEventMouseExited,
    NPCocoaEventMouseDragged,
    NPCocoaEventKeyDown,
    NPCocoaEventKeyUp,
    NPCocoaEventFlagsChanged,
    NPCocoaEventFocusChanged,
    NPCocoaEventWindowFocusChanged,
    NPCocoaEventScrollWheel,
    NPCocoaEventTextInput
} NPCocoaEventType;

typedef void NPNSString;
typedef void NPNSMenu;

typedef struct _NPCocoaEvent {
    NPCocoaEventType type;
    uint32_t version;
    union {
        struct {
            uint32_t modifierFlags;
            double   pluginX;
            double   pluginY;
            int32_t  buttonNumber;
            int32_t  clickCount;
            double   deltaX;
            double   deltaY;
            double   deltaZ;
        } mouse;
        struct {
            uint32_t    modifierFlags;
            NPNSString *characters;
            NPNSString *charactersIgnoringModifiers;
            NPBool      isARepeat;
            uint16_t    keyCode;
        } key;
        struct {
            CGContextRef context;
            double x;
            double y;
            double width;
            double height;
        } draw;
        struct {
            NPBool hasFocus;
        } focus;
        struct {
            NPNSString *text;
        } text;
    } data;
} NPCocoaEvent;

#ifdef __cplusplus
}
#endif

#endif /* MACFLASH_NPAPI_MAC_H */
