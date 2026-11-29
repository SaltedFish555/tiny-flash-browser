#ifndef MACFLASH_IPC_PROTOCOL_H
#define MACFLASH_IPC_PROTOCOL_H

#import <Foundation/Foundation.h>
#include <stdint.h>

typedef NS_ENUM(uint32_t, MFIPCMessageType) {
    // Lifecycle & Layout (Host -> Helper)
    MFMsgCreateInstance       = 100,
    MFMsgDestroyInstance      = 101,
    MFMsgSetGeometry          = 102,
    MFMsgEnvSnapshot          = 103,

    // Lifecycle & Rendering (Helper -> Host)
    MFMsgInstanceReady        = 200, // { instanceId, contextId, renderMode }
    MFMsgFrameReady           = 201, // Optional IOSurface / bitmap fallback frame
    MFMsgCursorChange         = 202,
    MFMsgLog                  = 203,
    MFMsgPerfStats            = 204, // { instanceId, fps, invPerSec, scale }

    // Input Events (Host -> Helper)
    MFMsgMouseEvent           = 300,
    MFMsgWheelEvent           = 301,
    MFMsgKeyEvent             = 302,
    MFMsgFocusEvent           = 303,
    MFMsgTextInputEvent       = 304,

    // Network Streams
    MFMsgStreamOpen           = 400, // Host -> Helper
    MFMsgStreamData           = 401, // Host -> Helper (binary payload = chunk)
    MFMsgStreamEnd            = 402, // Host -> Helper
    MFMsgGetURL               = 410, // Helper -> Host (NPN_GetURL / GetURLNotify)
    MFMsgPostURL              = 411, // Helper -> Host (NPN_PostURL / PostURLNotify, binary payload = post body)
    MFMsgURLNotify            = 412, // Host -> Helper (deliver NPP_URLNotify)
    MFMsgGetCookiesForURL     = 415, // Helper -> Host (sync NPN_GetValueForURL Cookie)
    MFMsgGetCookiesForURLReply = 416, // Host -> Helper

    // JS <-> Flash RPC (NPRuntime / ExternalInterface)
    MFMsgJSEval               = 500, // Helper -> Host (sync RPC)
    MFMsgJSEvalReply          = 501, // Host -> Helper
    MFMsgJSGetProp            = 502, // Helper -> Host (sync RPC)
    MFMsgJSGetPropReply       = 503, // Host -> Helper
    MFMsgJSSetProp            = 504, // Helper -> Host (sync RPC)
    MFMsgJSSetPropReply       = 505, // Host -> Helper
    MFMsgJSInvoke             = 506, // Helper -> Host (sync RPC)
    MFMsgJSInvokeReply        = 507, // Host -> Helper

    MFMsgFlashInvoke          = 520, // Host -> Helper (JS calling Flash method)
    MFMsgFlashInvokeReply     = 521, // Helper -> Host
    MFMsgTrampolineEval       = 522, // Helper -> Host (nested eval during FlashInvoke)
    MFMsgTrampolineEvalReply  = 523, // Host -> Helper
    MFMsgFlashCallbackAdded   = 524, // Helper -> Host (hint for JS proxy)
    MFMsgFlashHasMember       = 525, // Host -> Helper (universal NPObject hasMethod check)
    MFMsgFlashHasMemberReply  = 526, // Helper -> Host
};

// Frame wire header (16 bytes, all fields big-endian):
//   uint32_t bodyLength; // bytes following this 4-byte field: 12 + jsonLength + binaryLength
//   uint32_t msgType;
//   uint32_t requestId;
//   uint32_t jsonLength;
//   uint8_t  jsonBytes[jsonLength];
//   uint8_t  binaryBytes[bodyLength - 12 - jsonLength];

@interface MFIPCMessage : NSObject
@property (nonatomic, assign) MFIPCMessageType type;
@property (nonatomic, assign) uint32_t requestId;
@property (nonatomic, strong, nullable) NSDictionary *json;
@property (nonatomic, strong, nullable) NSData *binary;
@end

#endif /* MACFLASH_IPC_PROTOCOL_H */
