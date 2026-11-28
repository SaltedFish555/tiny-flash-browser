#import "InputEventBridge.h"
#import "PluginInstance.h"
#import "PluginLoader.h"

@implementation MFInputEventBridge

+ (void)dispatchMessage:(MFIPCMessage *)msg toInstance:(MFPluginInstance *)instance {
    if (!instance || instance.destroyed) return;
    NPPluginFuncs pf = instance.loader.pluginFuncs;
    if (!pf.event) return;

    NSDictionary *j = msg.json ?: @{};
    NPCocoaEvent ev;
    memset(&ev, 0, sizeof(ev));
    ev.version = 0;

    switch (msg.type) {
        case MFMsgMouseEvent: {
            NSString *kind = j[@"kind"] ?: @"move";
            if ([kind isEqualToString:@"down"]) ev.type = NPCocoaEventMouseDown;
            else if ([kind isEqualToString:@"up"]) ev.type = NPCocoaEventMouseUp;
            else if ([kind isEqualToString:@"drag"]) ev.type = NPCocoaEventMouseDragged;
            else if ([kind isEqualToString:@"enter"]) ev.type = NPCocoaEventMouseEntered;
            else if ([kind isEqualToString:@"exit"]) ev.type = NPCocoaEventMouseExited;
            else ev.type = NPCocoaEventMouseMoved;

            ev.data.mouse.modifierFlags = [j[@"modifiers"] unsignedIntValue];
            ev.data.mouse.pluginX = [j[@"x"] doubleValue];
            ev.data.mouse.pluginY = [j[@"y"] doubleValue];
            ev.data.mouse.buttonNumber = [j[@"button"] intValue];
            ev.data.mouse.clickCount = [j[@"clickCount"] intValue];
            pf.event(instance.npp, &ev);
            break;
        }
        case MFMsgWheelEvent: {
            ev.type = NPCocoaEventScrollWheel;
            ev.data.mouse.modifierFlags = [j[@"modifiers"] unsignedIntValue];
            ev.data.mouse.pluginX = [j[@"x"] doubleValue];
            ev.data.mouse.pluginY = [j[@"y"] doubleValue];
            ev.data.mouse.deltaX = [j[@"deltaX"] doubleValue];
            ev.data.mouse.deltaY = [j[@"deltaY"] doubleValue];
            ev.data.mouse.deltaZ = [j[@"deltaZ"] doubleValue];
            pf.event(instance.npp, &ev);
            break;
        }
        case MFMsgKeyEvent: {
            NSString *kind = j[@"kind"] ?: @"down";
            if ([kind isEqualToString:@"up"]) ev.type = NPCocoaEventKeyUp;
            else if ([kind isEqualToString:@"flags"]) ev.type = NPCocoaEventFlagsChanged;
            else ev.type = NPCocoaEventKeyDown;

            NSString *chars = j[@"characters"] ?: @"";
            NSString *charsNoMod = j[@"charactersIgnoringModifiers"] ?: chars;
            ev.data.key.modifierFlags = [j[@"modifiers"] unsignedIntValue];
            ev.data.key.characters = (__bridge NPNSString *)chars;
            ev.data.key.charactersIgnoringModifiers = (__bridge NPNSString *)charsNoMod;
            ev.data.key.isARepeat = [j[@"isRepeat"] boolValue] ? 1 : 0;
            ev.data.key.keyCode = (uint16_t)[j[@"keyCode"] unsignedShortValue];
            pf.event(instance.npp, &ev);

            // Also send TextInput event for printable keyDown so Flash TextField works reliably
            if (ev.type == NPCocoaEventKeyDown && chars.length > 0 && !(ev.data.key.modifierFlags & (NSEventModifierFlagCommand | NSEventModifierFlagControl))) {
                unichar ch = [chars characterAtIndex:0];
                if (ch >= 0x20 && ch != 0x7F && !(ch >= 0xF700 && ch <= 0xF8FF)) {
                    NPCocoaEvent textEv;
                    memset(&textEv, 0, sizeof(textEv));
                    textEv.type = NPCocoaEventTextInput;
                    textEv.data.text.text = (__bridge NPNSString *)chars;
                    pf.event(instance.npp, &textEv);
                }
            }
            break;
        }
        case MFMsgTextInputEvent: {
            NSString *text = j[@"text"] ?: @"";
            if (text.length == 0) return;
            ev.type = NPCocoaEventTextInput;
            ev.data.text.text = (__bridge NPNSString *)text;
            pf.event(instance.npp, &ev);
            break;
        }
        case MFMsgFocusEvent: {
            BOOL isWindow = [j[@"window"] boolValue];
            ev.type = isWindow ? NPCocoaEventWindowFocusChanged : NPCocoaEventFocusChanged;
            ev.data.focus.hasFocus = [j[@"focused"] boolValue] ? 1 : 0;
            pf.event(instance.npp, &ev);
            break;
        }
        default:
            break;
    }
}

+ (NPError)handlePopUpContextMenu:(NPNSMenu *)menu forInstance:(MFPluginInstance *)instance {
    NSMenu *nsMenu = (__bridge NSMenu *)menu;
    if (!nsMenu) return NPERR_INVALID_PARAM;
    NSPoint loc = [NSEvent mouseLocation];
    [nsMenu popUpMenuPositioningItem:nil atLocation:loc inView:nil];
    return NPERR_NO_ERROR;
}

@end
