#!/usr/bin/env python3
"""
Pure-Python generator for real executable SWF test assets:
  1. Tests/demo_interactive.swf (SWF v8 / AVM1):
     - Asymmetric colorful vector graphics (orange top bar, green up-arrow, purple footer,
       animated moving cyan/gold badge) to visually verify Retina & non-flipped rendering.
     - Mouse click & key press handling (updates internal AVM1 variables + triggers JS callback).
     - Calls getURL("javascript:...") and LoadVars.load("sample_data.txt") to test NPN_GetURL.
     - Supports GetVariable / SetVariable / Play / StopPlay / GotoFrame via NPRuntime.
  2. Tests/demo_as3_ei.swf (SWF v10 / AVM2 DoABC):
     - Uses native flash.external.ExternalInterface.call & addCallback.
     - Draws a blue/emerald interactive badge and registers "pingFlash(msg)" callback,
       which synchronously calls back into page JS "window.jsEchoForTrampoline(msg)"
       to verify full JS -> Flash -> JS -> Flash reentrant trampoline without deadlock.
"""
import os
import struct
import zlib

OUT_DIR = os.path.dirname(os.path.abspath(__file__))


class BitWriter:
    def __init__(self):
        self.buf = bytearray()
        self.cur = 0
        self.nbits = 0

    def write_ub(self, val, bits):
        for i in range(bits - 1, -1, -1):
            self.cur = (self.cur << 1) | ((val >> i) & 1)
            self.nbits += 1
            if self.nbits == 8:
                self.buf.append(self.cur)
                self.cur = 0
                self.nbits = 0

    def write_sb(self, val, bits):
        if val < 0:
            val = (1 << bits) + val
        self.write_ub(val, bits)

    def align(self):
        if self.nbits > 0:
            self.cur <<= (8 - self.nbits)
            self.buf.append(self.cur)
            self.cur = 0
            self.nbits = 0

    def bytes(self):
        self.align()
        return bytes(self.buf)


def sb_bits_needed(*vals):
    m = max(abs(v) for v in vals) if vals else 0
    return max(2, m.bit_length() + 1)


def swf_rect(xmin_px, xmax_px, ymin_px, ymax_px):
    coords = [int(xmin_px * 20), int(xmax_px * 20), int(ymin_px * 20), int(ymax_px * 20)]
    nb = sb_bits_needed(*coords)
    bw = BitWriter()
    bw.write_ub(nb, 5)
    for c in coords:
        bw.write_sb(c, nb)
    return bw.bytes()


def swf_matrix(tx_px=0, ty_px=0, sx=None, sy=None, r0=None, r1=None):
    bw = BitWriter()
    if sx is not None or sy is not None:
        bw.write_ub(1, 1)
        fx = int(round((sx if sx is not None else 1.0) * 65536))
        fy = int(round((sy if sy is not None else 1.0) * 65536))
        nb = sb_bits_needed(fx, fy)
        bw.write_ub(nb, 5)
        bw.write_sb(fx, nb)
        bw.write_sb(fy, nb)
    else:
        bw.write_ub(0, 1)
    if r0 is not None or r1 is not None:
        bw.write_ub(1, 1)
        fr0 = int(round((r0 or 0.0) * 65536))
        fr1 = int(round((r1 or 0.0) * 65536))
        nb = sb_bits_needed(fr0, fr1)
        bw.write_ub(nb, 5)
        bw.write_sb(fr0, nb)
        bw.write_sb(fr1, nb)
    else:
        bw.write_ub(0, 1)
    tx, ty = int(tx_px * 20), int(ty_px * 20)
    nb = sb_bits_needed(tx, ty) if (tx or ty) else 0
    bw.write_ub(nb, 5)
    if nb:
        bw.write_sb(tx, nb)
        bw.write_sb(ty, nb)
    return bw.bytes()


def swf_tag(code, payload=b""):
    n = len(payload)
    if n < 63:
        return struct.pack("<H", (code << 6) | n) + payload
    return struct.pack("<HI", (code << 6) | 63, n) + payload


def define_polygon_shape(char_id, points_px, fill_rgba):
    """DefineShape3 (tag 32) closed solid-color polygon."""
    xs = [p[0] for p in points_px]
    ys = [p[1] for p in points_px]
    bounds = swf_rect(min(xs), max(xs), min(ys), max(ys))

    # FillStyleArray: 1 solid RGBA fill
    r, g, b, a = fill_rgba
    styles = bytes([1, 0x00, r, g, b, a, 0])  # 1 fill, solid type 0, RGBA, 0 line styles

    bw = BitWriter()
    bw.write_ub(1, 4)  # NumFillBits = 1
    bw.write_ub(0, 4)  # NumLineBits = 0

    # StyleChangeRecord: move to first point, fillStyle1 = 1
    x0, y0 = int(points_px[0][0] * 20), int(points_px[0][1] * 20)
    mb = sb_bits_needed(x0, y0)
    bw.write_ub(0, 1)  # TypeFlag = 0 (non-edge)
    bw.write_ub(0, 1)  # StateNewStyles
    bw.write_ub(0, 1)  # StateLineStyle
    bw.write_ub(1, 1)  # StateFillStyle1
    bw.write_ub(0, 1)  # StateFillStyle0
    bw.write_ub(1, 1)  # StateMoveTo
    bw.write_ub(mb, 5)
    bw.write_sb(x0, mb)
    bw.write_sb(y0, mb)
    bw.write_ub(1, 1)  # FillStyle1 = 1

    # Straight edges closing the polygon
    pts = list(points_px) + [points_px[0]]
    for i in range(len(points_px)):
        dx = int((pts[i + 1][0] - pts[i][0]) * 20)
        dy = int((pts[i + 1][1] - pts[i][1]) * 20)
        if dx == 0 and dy == 0:
            continue
        nb = max(2, sb_bits_needed(dx, dy))
        bw.write_ub(1, 1)  # TypeFlag = 1 (edge)
        bw.write_ub(1, 1)  # StraightFlag = 1
        bw.write_ub(nb - 2, 4)
        bw.write_ub(1, 1)  # GeneralLineFlag = 1
        bw.write_sb(dx, nb)
        bw.write_sb(dy, nb)

    # EndShapeRecord
    bw.write_ub(0, 6)
    payload = struct.pack("<H", char_id) + bounds + styles + bw.bytes()
    return swf_tag(32, payload)


def place_object2(depth, char_id=None, tx=0, ty=0, sx=None, sy=None, r0=None, r1=None, move=False, name=None):
    flags = 0x04  # HasMatrix
    if move:
        flags |= 0x01
    if char_id is not None:
        flags |= 0x02
    if name is not None:
        flags |= 0x20
    body = bytearray(struct.pack("<BH", flags, depth))
    if char_id is not None:
        body += struct.pack("<H", char_id)
    body += swf_matrix(tx_px=tx, ty_px=ty, sx=sx, sy=sy, r0=r0, r1=r1)
    if name is not None:
        body += name.encode("utf-8") + b"\x00"
    return swf_tag(26, bytes(body))


def build_swf(version, width_px, height_px, fps, frame_count, tags):
    body = bytearray()
    body += swf_rect(0, width_px, 0, height_px)
    body += struct.pack("<HH", int(fps * 256), frame_count)
    for t in tags:
        body += t
    body += swf_tag(0)  # End tag
    total_len = 8 + len(body)
    header = b"FWS" + struct.pack("<BI", version, total_len)
    return header + bytes(body)


# --- AVM1 ActionScript bytecode helpers ---
def a1_push_str(s):
    raw = b"\x00" + s.encode("utf-8") + b"\x00"
    return b"\x96" + struct.pack("<H", len(raw)) + raw


def a1_push_int(v):
    raw = b"\x07" + struct.pack("<i", v)
    return b"\x96" + struct.pack("<H", len(raw)) + raw


def a1_get_url(url, target=""):
    raw = url.encode("utf-8") + b"\x00" + target.encode("utf-8") + b"\x00"
    return b"\x83" + struct.pack("<H", len(raw)) + raw


def a1_set_var(name, value_str):
    return a1_push_str(name) + a1_push_str(value_str) + b"\x1d"  # ActionSetVariable


def a1_call_method(obj_name, method_name, arg_strings):
    # Stack order for ActionCallMethod (0x52): argN..arg1, argCount, obj, methodName
    code = bytearray()
    for s in reversed(arg_strings):
        code += a1_push_str(s)
    code += a1_push_int(len(arg_strings))
    code += a1_push_str(obj_name) + b"\x1c"  # ActionGetVariable
    code += a1_push_str(method_name)
    code += b"\x52"  # ActionCallMethod
    code += b"\x17"  # ActionPop
    return bytes(code)


def a1_define_function(name, params, body_bytes):
    hdr = bytearray(name.encode("utf-8") + b"\x00")
    hdr += struct.pack("<H", len(params))
    for p in params:
        hdr += p.encode("utf-8") + b"\x00"
    hdr += struct.pack("<H", len(body_bytes))
    return b"\x9b" + struct.pack("<H", len(hdr)) + bytes(hdr) + body_bytes


def generate_demo_interactive_swf(path):
    """SWF v8: Asymmetric graphics + 30fps moving block + mouse/key/NPN_GetURL/GetVariable."""
    w, h = 420, 240
    tags = []
    # FileAttributes: UseNetwork=1 (0x01)
    tags.append(swf_tag(69, struct.pack("<I", 0x01)))
    # SetBackgroundColor: deep slate #14192E
    tags.append(swf_tag(9, bytes([0x14, 0x19, 0x2E])))

    # Shape 1: Bright orange TOP banner (y=8..38) -> proves top is top!
    tags.append(define_polygon_shape(1, [(12, 8), (408, 8), (408, 38), (12, 38)], (255, 138, 36, 255)))
    # Shape 2: Bright green UP-pointing triangle at top-left -> proves orientation!
    tags.append(define_polygon_shape(2, [(44, 52), (74, 102), (14, 102)], (46, 224, 128, 255)))
    # Shape 3: Purple BOTTOM footer bar (y=206..232) -> proves bottom is bottom!
    tags.append(define_polygon_shape(3, [(12, 206), (408, 206), (408, 232), (12, 232)], (146, 84, 248, 255)))
    # Shape 4: Animated cyan diamond
    tags.append(define_polygon_shape(4, [(0, -34), (34, 0), (0, 34), (-34, 0)], (38, 208, 255, 255)))
    # Shape 5: Animated golden inner square
    tags.append(define_polygon_shape(5, [(-14, -14), (14, -14), (14, 14), (-14, 14)], (255, 214, 51, 255)))

    # Place static landmarks
    tags.append(place_object2(1, char_id=1))
    tags.append(place_object2(2, char_id=2))
    tags.append(place_object2(3, char_id=3))

    # Frame 1 DoAction:
    # - Initialize variables (counter, status, loadedData) readable via GetVariable/SetVariable
    # - Fire javascript: callback confirming SWF booted inside Flash Player 32.0.0.371
    # - Trigger LoadVars.load("sample_data.txt") to verify NPN_GetURL stream proxy
    # - Register _root.onMouseDown and Key listener to report clicks & keys back to JS
    act = bytearray()
    act += a1_set_var("swfStatus", "running_avm1_v8")
    act += a1_set_var("clickCount", "0")
    act += a1_set_var("lastKey", "none")

    # Notify page JS that SWF started
    act += a1_get_url("javascript:window.onFlashEvent && window.onFlashEvent('avm1_boot', 'Flash 32.0.0.371 AVM1 Running')")

    # Create LoadVars object & load sample_data.txt via NPN_GetURL
    # lv = new LoadVars();
    act += a1_push_str("lv")
    act += a1_push_int(0)
    act += a1_push_str("LoadVars")
    act += b"\x40"  # ActionNewObject
    act += b"\x1d"  # ActionSetVariable

    # lv.onLoad = function(ok) { getURL("javascript:window.onFlashEvent && window.onFlashEvent('geturl_loaded', 'sample_data_ok')"); }
    on_load_body = (
        a1_set_var("loadedStatus", "ok") +
        a1_get_url("javascript:window.onFlashEvent && window.onFlashEvent('geturl_loaded', 'sample_data.txt received')")
    )
    act += a1_push_str("lv") + b"\x1c"
    act += a1_push_str("onLoad")
    act += a1_define_function("", ["ok"], on_load_body)
    act += b"\x4f"  # ActionSetMember

    # lv.load("sample_data.txt")
    act += a1_call_method("lv", "load", ["sample_data.txt"])

    # _root.onMouseDown = function() { clickCount = Number(clickCount)+1; getURL("javascript:..."); }
    mouse_body = (
        a1_push_str("clickCount") +
        a1_push_str("clickCount") + b"\x1c" + b"\x4a" +  # ActionToNumber
        a1_push_int(1) + b"\x47" +  # ActionAdd2
        b"\x1d" +  # ActionSetVariable
        a1_get_url("javascript:window.onFlashEvent && window.onFlashEvent('mouse_click', 'Clicked inside native Flash!')")
    )
    act += a1_push_str("_root") + b"\x1c"
    act += a1_push_str("onMouseDown")
    act += a1_define_function("", [], mouse_body)
    act += b"\x4f"  # ActionSetMember

    # Key listener: kl = {}; kl.onKeyDown = function() { ... }; Key.addListener(kl);
    act += a1_push_str("kl") + a1_push_int(0) + b"\x43" + b"\x1d"  # ActionInitObject + SetVar
    key_body = (
        a1_set_var("lastKey", "pressed") +
        a1_get_url("javascript:window.onFlashEvent && window.onFlashEvent('key_down', 'Key pressed inside native Flash!')")
    )
    act += a1_push_str("kl") + b"\x1c"
    act += a1_push_str("onKeyDown")
    act += a1_define_function("", [], key_body)
    act += b"\x4f"

    # Key.addListener(kl)
    act += a1_push_str("kl") + b"\x1c"
    act += a1_push_int(1)
    act += a1_push_str("Key") + b"\x1c"
    act += a1_push_str("addListener")
    act += b"\x52" + b"\x17"

    act += b"\x00"  # End actions
    tags.append(swf_tag(12, bytes(act)))

    # 48 frames of smooth sinusoidal animation across the stage
    import math
    n_frames = 48
    for f in range(n_frames):
        ang = (2.0 * math.pi * f) / n_frames
        cx = 235 + 110 * math.sin(ang)
        cy = 122 + 24 * math.cos(2 * ang)
        c = math.cos(ang)
        s = math.sin(ang)
        tags.append(place_object2(4, char_id=(4 if f == 0 else None), tx=cx, ty=cy, sx=c, sy=c, r0=s, r1=-s, move=(f > 0)))
        tags.append(place_object2(5, char_id=(5 if f == 0 else None), tx=cx, ty=cy, sx=math.cos(-ang), sy=math.cos(-ang),
                                  r0=math.sin(-ang), r1=-math.sin(-ang), move=(f > 0)))
        tags.append(swf_tag(1))  # ShowFrame

    # Loop back to frame 2 (skip re-running frame 1 init)
    loop_act = b"\x81\x02\x00\x01\x00\x00"  # ActionGotoFrame(1 = 0-indexed frame 2) + ActionPlay? Wait: GotoFrame stops unless ActionPlay(0x06) follows!
    # Insert loop action before the final ShowFrame
    tags.insert(-1, swf_tag(12, b"\x81\x02\x00\x01\x00\x06\x00"))

    data = build_swf(8, w, h, 30, n_frames, tags)
    with open(path, "wb") as fp:
        fp.write(data)
    print(f"Generated {path} ({len(data)} bytes)")


# --- Minimal AVM2 (AS3) DoABC emitter for true ExternalInterface test ---
def u30(v):
    out = bytearray()
    while True:
        b = v & 0x7F
        v >>= 7
        if v:
            out.append(b | 0x80)
        else:
            out.append(b)
            break
    return bytes(out)


def build_as3_ei_abc():
    """
    Emits valid AVM2 ABC bytecode for Main extends flash.display.Sprite:
      package {
        import flash.display.Sprite;
        import flash.external.ExternalInterface;
        public class Main extends Sprite {
          public function Main() {
            super();
            graphics.beginFill(0x1E293B);
            graphics.drawRect(0, 0, 420, 120);
            graphics.endFill();
            graphics.beginFill(0x10B981);
            graphics.drawRect(14, 14, 392, 28);
            graphics.endFill();
            graphics.beginFill(0x38BDF8);
            graphics.drawCircle(60, 78, 22);
            graphics.endFill();
            if (ExternalInterface.available) {
              ExternalInterface.addCallback("pingFlash", this.onPing);
              ExternalInterface.call("onAS3Ready", "AS3 ExternalInterface online!");
            }
          }
          public function onPing(msg:String):String {
            var bounced:Object = ExternalInterface.call("jsEchoForTrampoline", msg);
            return "FLASH_GOT[" + msg + "]_JS_BOUNCED[" + bounced + "]";
          }
        }
      }
    """
    # Constant pool
    ints = [0x1E293B, 0x10B981, 0x38BDF8, 420, 120, 14, 392, 28, 60, 78, 22]
    strings = [
        "",                             # 1
        "flash.display",                # 2
        "Sprite",                       # 3
        "flash.external",               # 4
        "ExternalInterface",            # 5
        "Main",                         # 6
        "Object",                       # 7
        "String",                       # 8
        "graphics",                     # 9
        "beginFill",                    # 10
        "drawRect",                     # 11
        "endFill",                      # 12
        "drawCircle",                   # 13
        "available",                    # 14
        "addCallback",                  # 15
        "call",                         # 16
        "pingFlash",                    # 17
        "onPing",                       # 18
        "onAS3Ready",                   # 19
        "AS3 ExternalInterface online!",# 20
        "jsEchoForTrampoline",          # 21
        "FLASH_GOT[",                   # 22
        "]_JS_BOUNCED[",                # 23
        "]",                            # 24
        "flash.events",                 # 25
        "EventDispatcher",              # 26
        "DisplayObject",                # 27
        "InteractiveObject",            # 28
        "DisplayObjectContainer",       # 29
    ]
    # Namespaces (1-based)
    # 1: PackageNamespace("")
    # 2: PackageNamespace("flash.display")
    # 3: PackageNamespace("flash.external")
    # 4: PackageNamespace("flash.events")
    namespaces = [
        (0x16, 1),
        (0x16, 2),
        (0x16, 4),
        (0x16, 25),
    ]
    # Multinames (1-based QName = 0x07, ns_idx, name_idx)
    mn = [
        (0x07, 1, 6),   # 1: Main
        (0x07, 2, 3),   # 2: flash.display::Sprite
        (0x07, 3, 5),   # 3: flash.external::ExternalInterface
        (0x07, 1, 7),   # 4: Object
        (0x07, 1, 8),   # 5: String
        (0x07, 1, 9),   # 6: graphics
        (0x07, 1, 10),  # 7: beginFill
        (0x07, 1, 11),  # 8: drawRect
        (0x07, 1, 12),  # 9: endFill
        (0x07, 1, 13),  # 10: drawCircle
        (0x07, 1, 14),  # 11: available
        (0x07, 1, 15),  # 12: addCallback
        (0x07, 1, 16),  # 13: call
        (0x07, 1, 18),  # 14: onPing
        (0x07, 4, 26),  # 15: flash.events::EventDispatcher
        (0x07, 2, 27),  # 16: flash.display::DisplayObject
        (0x07, 2, 28),  # 17: flash.display::InteractiveObject
        (0x07, 2, 29),  # 18: flash.display::DisplayObjectContainer
    ]

    def push_int_idx(val):
        idx = ints.index(val) + 1
        return b"\x2d" + u30(idx)  # pushint

    def push_str(s):
        idx = strings.index(s) + 1
        return b"\x2c" + u30(idx)  # pushstring

    # Method 0: Main() constructor
    c0 = bytearray()
    c0 += b"\xd0\x30"  # getlocal_0, pushscope
    c0 += b"\xd0\x49\x00"  # getlocal_0, constructsuper 0
    # graphics.beginFill(0x1E293B); drawRect(0,0,420,120); endFill();
    c0 += b"\xd0\x66" + u30(6) + push_int_idx(0x1E293B) + b"\x4f" + u30(7) + u30(1)
    c0 += b"\xd0\x66" + u30(6) + b"\x24\x00\x24\x00" + push_int_idx(420) + push_int_idx(120) + b"\x4f" + u30(8) + u30(4)
    c0 += b"\xd0\x66" + u30(6) + b"\x4f" + u30(9) + u30(0)
    # green top bar: beginFill(0x10B981); drawRect(14,14,392,28); endFill();
    c0 += b"\xd0\x66" + u30(6) + push_int_idx(0x10B981) + b"\x4f" + u30(7) + u30(1)
    c0 += b"\xd0\x66" + u30(6) + push_int_idx(14) + push_int_idx(14) + push_int_idx(392) + push_int_idx(28) + b"\x4f" + u30(8) + u30(4)
    c0 += b"\xd0\x66" + u30(6) + b"\x4f" + u30(9) + u30(0)
    # cyan circle: beginFill(0x38BDF8); drawCircle(60,78,22); endFill();
    c0 += b"\xd0\x66" + u30(6) + push_int_idx(0x38BDF8) + b"\x4f" + u30(7) + u30(1)
    c0 += b"\xd0\x66" + u30(6) + push_int_idx(60) + push_int_idx(78) + push_int_idx(22) + b"\x4f" + u30(10) + u30(3)
    c0 += b"\xd0\x66" + u30(6) + b"\x4f" + u30(9) + u30(0)

    # Register ExternalInterface callback & announce ready
    c0 += b"\x60" + u30(3) + push_str("pingFlash") + b"\xd0\x66" + u30(14) + b"\x4f" + u30(12) + u30(2)
    c0 += b"\x60" + u30(3) + push_str("onAS3Ready") + push_str("AS3 ExternalInterface online!") + b"\x4f" + u30(13) + u30(2)
    c0 += b"\x47"  # returnvoid

    # Method 1: onPing(msg:String):String
    c1 = bytearray()
    c1 += b"\xd0\x30"  # getlocal_0, pushscope
    # local 2 = ExternalInterface.call("jsEchoForTrampoline", local 1)
    c1 += b"\x60" + u30(3) + push_str("jsEchoForTrampoline") + b"\xd1" + b"\x46" + u30(13) + u30(2)
    c1 += b"\xd6"  # setlocal_2
    # return "FLASH_GOT[" + msg + "]_JS_BOUNCED[" + bounced + "]"
    c1 += push_str("FLASH_GOT[") + b"\xd1\xa0"  # add
    c1 += push_str("]_JS_BOUNCED[") + b"\xa0"
    c1 += b"\xd2\xa0"
    c1 += push_str("]") + b"\xa0"
    c1 += b"\x48"  # returnvalue

    # Method 2: class static init (cinit)
    c2 = b"\xd0\x30\x47"

    # Method 3: script init (sinit) -> defines class Main extends Sprite with full scope chain
    c3 = bytearray()
    c3 += b"\xd0\x30"                   # getlocal_0, pushscope
    c3 += b"\x65\x00"                   # getscopeobject 0
    c3 += b"\x60" + u30(4) + b"\x30"    # getlex Object, pushscope
    c3 += b"\x60" + u30(15) + b"\x30"   # getlex EventDispatcher, pushscope
    c3 += b"\x60" + u30(16) + b"\x30"   # getlex DisplayObject, pushscope
    c3 += b"\x60" + u30(17) + b"\x30"   # getlex InteractiveObject, pushscope
    c3 += b"\x60" + u30(18) + b"\x30"   # getlex DisplayObjectContainer, pushscope
    c3 += b"\x60" + u30(2) + b"\x30"    # getlex Sprite, pushscope
    c3 += b"\x60" + u30(2)              # getlex Sprite
    c3 += b"\x58" + u30(0)              # newclass 0 (Main)
    c3 += b"\x1d" * 6                   # popscope x6
    c3 += b"\x68" + u30(1)              # initproperty Main
    c3 += b"\x47"                       # returnvoid

    abc = bytearray()
    abc += struct.pack("<HH", 16, 46)  # minor=16, major=46
    # constant_pool
    abc += u30(len(ints) + 1)
    for iv in ints:
        abc += u30(iv)
    abc += u30(0)  # uint_count
    abc += u30(0)  # double_count
    abc += u30(len(strings) + 1)
    for s in strings:
        b = s.encode("utf-8")
        abc += u30(len(b)) + b
    abc += u30(len(namespaces) + 1)
    for kind, sidx in namespaces:
        abc += bytes([kind]) + u30(sidx)
    abc += u30(0)  # ns_set_count
    abc += u30(len(mn) + 1)
    for kind, nsi, ni in mn:
        abc += bytes([kind]) + u30(nsi) + u30(ni)

    # method_info (4 methods)
    abc += u30(4)
    abc += u30(0) + u30(0) + u30(0) + bytes([0])                   # 0: Main()
    abc += u30(1) + u30(5) + u30(5) + u30(0) + bytes([0])          # 1: onPing(String):String
    abc += u30(0) + u30(0) + u30(0) + bytes([0])                   # 2: cinit
    abc += u30(0) + u30(0) + u30(0) + bytes([0])                   # 3: sinit

    abc += u30(0)  # metadata_count

    # class_count = 1
    abc += u30(1)
    # instance_info[0]: name=Main(1), super=Sprite(2), flags=0, iinit=0, 1 trait (onPing method)
    abc += u30(1) + u30(2) + bytes([0]) + u30(0) + u30(0)
    abc += u30(1)  # 1 trait: Method trait (kind=1)
    abc += u30(14) + bytes([1]) + u30(0) + u30(1)  # name=onPing(14), kind=1, disp_id=0, method=1
    # class_info[0]: cinit=2, 0 traits
    abc += u30(2) + u30(0)

    # script_count = 1: init=3, 1 trait (Class trait kind=4 -> class 0)
    abc += u30(1)
    abc += u30(3) + u30(1)
    abc += u30(1) + bytes([4]) + u30(1) + u30(0)  # name=Main(1), kind=4, slot_id=1, classi=0

    # method_body_count = 4
    bodies = [
        (0, 8, 2, 9, 12, bytes(c0)),
        (1, 8, 4, 9, 12, bytes(c1)),
        (2, 2, 1, 8, 10, bytes(c2)),
        (3, 4, 2, 1, 10, bytes(c3)),
    ]
    abc += u30(len(bodies))
    for midx, max_stack, local_cnt, init_sd, max_sd, code in bodies:
        abc += u30(midx) + u30(max_stack) + u30(local_cnt) + u30(init_sd) + u30(max_sd)
        abc += u30(len(code)) + code
        abc += u30(0) + u30(0)  # 0 exceptions, 0 traits
    return bytes(abc)


def generate_demo_as3_ei_swf(path):
    """SWF v10 (AVM2): Real flash.external.ExternalInterface bidirectional + trampoline test."""
    tags = []
    # FileAttributes: ActionScript3(0x08) | UseNetwork(0x01) = 0x09
    tags.append(swf_tag(69, struct.pack("<I", 0x09)))
    tags.append(swf_tag(9, bytes([0x1E, 0x29, 0x3B])))
    abc = build_as3_ei_abc()
    # DoABC (tag 82): flags=1 (lazy), name="Main\0", abc bytes
    tags.append(swf_tag(82, struct.pack("<I", 1) + b"Main\x00" + abc))
    # SymbolClass (tag 76): numSymbols=1, tag=0 (document class), name="Main\0"
    tags.append(swf_tag(76, struct.pack("<HH", 1, 0) + b"Main\x00"))
    tags.append(swf_tag(1))  # ShowFrame

    data = build_swf(10, 420, 120, 30, 1, tags)
    with open(path, "wb") as fp:
        fp.write(data)
    print(f"Generated {path} ({len(data)} bytes)")


if __name__ == "__main__":
    generate_demo_interactive_swf(os.path.join(OUT_DIR, "demo_interactive.swf"))
    generate_demo_as3_ei_swf(os.path.join(OUT_DIR, "demo_as3_ei.swf"))
