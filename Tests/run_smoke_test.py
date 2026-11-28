#!/usr/bin/env python3
"""
End-to-end protocol smoke test for x86_64 MacFlashPluginHost against real Flash Player.plugin (32.0.0.371).
Verifies:
  1. Helper boot + Unix Domain Socket connection + NP_Initialize + NPP_New.
  2. Non-zero CAContext contextId allocation & CoreAnimation layer creation.
  3. Streaming demo_interactive.swf -> verifies NPN_GetURL("sample_data.txt") + JS callback + GetVariable/SetVariable + mouse click.
  4. Streaming demo_as3_ei.swf -> verifies AS3 ExternalInterface.call("onAS3Ready") + synchronous CallFunction("pingFlash")
     with nested TrampolineEval ("jsEchoForTrampoline") -> exact round-trip return value!
  5. Optional bitmap frame capture check (verifies non-empty rendered pixels!).
"""
import json
import os
import socket
import struct
import subprocess
import sys
import tempfile
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
HELPER = os.path.join(ROOT, "build/MacFlashBrowser.app/Contents/Helpers/MacFlashPluginHost")
PLUGIN = os.path.join(ROOT, "Flash Player.plugin")

# Message types matching Shared/IPCProtocol.h
MSG_CREATE_INSTANCE = 100
MSG_DESTROY_INSTANCE = 101
MSG_SET_GEOMETRY = 102
MSG_INSTANCE_READY = 200
MSG_FRAME_READY = 201
MSG_MOUSE_EVENT = 300
MSG_STREAM_OPEN = 400
MSG_STREAM_DATA = 401
MSG_STREAM_END = 402
MSG_GET_URL = 410
MSG_JS_EVAL = 500
MSG_JS_EVAL_REPLY = 501
MSG_FLASH_INVOKE = 520
MSG_FLASH_INVOKE_REPLY = 521
MSG_TRAMPOLINE_EVAL = 522
MSG_TRAMPOLINE_EVAL_REPLY = 523


def send_frame(conn, msg_type, req_id=0, obj=None, binary=b""):
    jbytes = json.dumps(obj).encode("utf-8") if obj is not None else b""
    body_len = 12 + len(jbytes) + len(binary)
    hdr = struct.pack(">IIII", body_len, msg_type, req_id, len(jbytes))
    conn.sendall(hdr + jbytes + binary)


def recv_exact(conn, n):
    buf = bytearray()
    while len(buf) < n:
        chunk = conn.recv(n - len(buf))
        if not chunk:
            raise EOFError("Socket closed")
        buf.extend(chunk)
    return bytes(buf)


def recv_frame(conn, timeout=5.0):
    conn.settimeout(timeout)
    body_len = struct.unpack(">I", recv_exact(conn, 4))[0]
    body = recv_exact(conn, body_len)
    msg_type, req_id, jlen = struct.unpack(">III", body[:12])
    jobj = json.loads(body[12:12 + jlen].decode("utf-8")) if jlen else {}
    bdata = body[12 + jlen:]
    return msg_type, req_id, jobj, bdata


def stream_file(conn, inst_id, stream_id, file_path, url, mime, want_notify=False, notify_id=0):
    with open(file_path, "rb") as f:
        data = f.read()
    send_frame(conn, MSG_STREAM_OPEN, 0, {
        "instanceId": inst_id,
        "streamId": stream_id,
        "url": url,
        "mimeType": mime,
        "totalLength": len(data),
        "lastModified": 0,
        "headers": f"HTTP/1.1 200 OK\r\nContent-Type: {mime}\r\nContent-Length: {len(data)}\r\n\r\n",
        "wantNotify": want_notify,
        "notifyId": notify_id,
    })
    for off in range(0, len(data), 32768):
        send_frame(conn, MSG_STREAM_DATA, 0, {"instanceId": inst_id, "streamId": stream_id}, data[off:off + 32768])
    send_frame(conn, MSG_STREAM_END, 0, {"instanceId": inst_id, "streamId": stream_id, "reason": 0})


def main():
    assert os.path.exists(HELPER), f"Helper missing: {HELPER}. Run ./build.sh first."
    assert os.path.exists(PLUGIN), f"Plugin missing: {PLUGIN}"

    sock_path = os.path.join(tempfile.gettempdir(), f"macflash_smoke_{os.getpid()}.sock")
    if os.path.exists(sock_path):
        os.unlink(sock_path)

    srv = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    srv.bind(sock_path)
    srv.listen(1)
    srv.settimeout(10.0)

    env = os.environ.copy()
    env["MACFLASH_RENDER_MODE"] = "bitmap"  # Also verifies actual rendered non-empty pixels in addition to contextId!
    proc = subprocess.Popen(
        [HELPER, "--socket", sock_path, "--plugin", PLUGIN, "--parent-pid", str(os.getpid())],
        env=env,
        stderr=subprocess.PIPE,
        text=True,
    )

    try:
        conn, _ = srv.accept()
        print("[PASS] Helper connected over Unix Domain Socket")

        # --- Test 1: AVM1 interactive SWF ---
        avm1_swf = os.path.join(ROOT, "Tests/demo_interactive.swf")
        sample_txt = os.path.join(ROOT, "Tests/sample_data.txt")
        send_frame(conn, MSG_CREATE_INSTANCE, 1, {
            "instanceId": "inst_avm1",
            "params": {"src": "http://127.0.0.1:8080/demo_interactive.swf", "wmode": "direct", "allowScriptAccess": "always", "id": "swfAvm1"},
            "pageURL": "http://127.0.0.1:8080/test_page.html",
            "env": {"href": "http://127.0.0.1:8080/test_page.html", "hostname": "127.0.0.1", "elementId": "swfAvm1"},
            "width": 420, "height": 240, "scaleFactor": 1.0,
        })
        t, rid, j, _ = recv_frame(conn)
        assert t == MSG_INSTANCE_READY and j.get("ok") and j.get("contextId", 0) > 0, f"Bad ready: {j}"
        print(f"[PASS] AVM1 instance ready: contextId={j['contextId']} drawingModel={j['drawingModel']} eventModel={j['eventModel']}")

        stream_file(conn, "inst_avm1", "s_main_1", avm1_swf, "http://127.0.0.1:8080/demo_interactive.swf", "application/x-shockwave-flash")

        got_boot_js = False
        got_sample_geturl = False
        got_geturl_done_js = False
        got_nonblank_pixels = False

        deadline = time.time() + 4.0
        while time.time() < deadline and not (got_boot_js and got_sample_geturl and got_geturl_done_js and got_nonblank_pixels):
            try:
                t, rid, j, bdata = recv_frame(conn, timeout=0.5)
            except socket.timeout:
                continue
            if t == MSG_JS_EVAL:
                sc = j.get("script", "")
                if "avm1_boot" in sc:
                    got_boot_js = True
                if "geturl_loaded" in sc:
                    got_geturl_done_js = True
                send_frame(conn, MSG_JS_EVAL_REPLY, rid, {"ok": True, "result": {"t": "string", "v": "ok"}})
            elif t == MSG_GET_URL:
                u = j.get("url", "")
                if "sample_data.txt" in u:
                    got_sample_geturl = True
                    stream_file(conn, "inst_avm1", "s_sub_1", sample_txt, "http://127.0.0.1:8080/sample_data.txt",
                                "text/plain", want_notify=j.get("wantNotify", False), notify_id=j.get("notifyId", 0))
            elif t == MSG_FRAME_READY and len(bdata) > 0:
                if any(b != 0 for b in bdata[::64]):
                    got_nonblank_pixels = True

        print(f"[INFO] AVM1 signals: boot_js={got_boot_js} sample_geturl={got_sample_geturl} geturl_done={got_geturl_done_js} nonblank_pixels={got_nonblank_pixels}")
        assert got_boot_js, "Expected AVM1 boot JS callback"
        assert got_sample_geturl, "Expected AVM1 NPN_GetURL for sample_data.txt"
        assert got_nonblank_pixels, "Expected non-blank rendered Flash frame pixels"
        print("[PASS] AVM1 rendered non-blank pixels + fired JS callback + NPN_GetURL stream proxy!")

        # Test GetVariable / SetVariable via FlashInvoke
        send_frame(conn, MSG_FLASH_INVOKE, 10, {
            "instanceId": "inst_avm1",
            "method": "GetVariable",
            "args": [{"t": "string", "v": "swfStatus"}],
        })
        while True:
            t, rid, j, _ = recv_frame(conn, timeout=3.0)
            if t == MSG_FLASH_INVOKE_REPLY and rid == 10:
                assert j.get("ok") and j["result"].get("v") == "running_avm1_v8", f"Unexpected GetVariable: {j}"
                print(f"[PASS] JS -> AVM1 GetVariable('swfStatus') == {j['result']['v']!r}")
                break
            elif t == MSG_JS_EVAL:
                send_frame(conn, MSG_JS_EVAL_REPLY, rid, {"ok": True, "result": {"t": "void"}})

        # Simulate mouse click inside Flash
        send_frame(conn, MSG_MOUSE_EVENT, 0, {"instanceId": "inst_avm1", "kind": "down", "x": 100, "y": 100, "button": 0, "clickCount": 1, "modifiers": 0})
        send_frame(conn, MSG_MOUSE_EVENT, 0, {"instanceId": "inst_avm1", "kind": "up", "x": 100, "y": 100, "button": 0, "clickCount": 1, "modifiers": 0})
        got_click = False
        click_deadline = time.time() + 2.0
        while time.time() < click_deadline and not got_click:
            try:
                t, rid, j, _ = recv_frame(conn, timeout=0.3)
            except socket.timeout:
                continue
            if t == MSG_JS_EVAL:
                if "mouse_click" in j.get("script", ""):
                    got_click = True
                send_frame(conn, MSG_JS_EVAL_REPLY, rid, {"ok": True, "result": {"t": "void"}})
        assert got_click, "Expected mouse_click callback after simulated click"
        print("[PASS] Mouse event forwarded via NPCocoaEvent and handled by Flash!")

        # --- Test 2: AS3 ExternalInterface + Synchronous Trampoline ---
        as3_swf = os.path.join(ROOT, "Tests/demo_as3_ei.swf")
        send_frame(conn, MSG_CREATE_INSTANCE, 2, {
            "instanceId": "inst_as3",
            "params": {"src": "http://127.0.0.1:8080/demo_as3_ei.swf", "wmode": "direct", "allowScriptAccess": "always", "id": "swfAs3", "name": "swfAs3"},
            "pageURL": "http://127.0.0.1:8080/test_page.html",
            "env": {"href": "http://127.0.0.1:8080/test_page.html", "hostname": "127.0.0.1", "elementId": "swfAs3"},
            "width": 420, "height": 120, "scaleFactor": 1.0,
        })
        while True:
            t, rid, j, _ = recv_frame(conn, timeout=3.0)
            if t == MSG_INSTANCE_READY and rid == 2:
                assert j.get("ok") and j.get("contextId", 0) > 0, f"Bad AS3 ready: {j}"
                print(f"[PASS] AS3 instance ready: contextId={j['contextId']}")
                break
            elif t == MSG_JS_EVAL:
                send_frame(conn, MSG_JS_EVAL_REPLY, rid, {"ok": True, "result": {"t": "void"}})

        stream_file(conn, "inst_as3", "s_main_2", as3_swf, "http://127.0.0.1:8080/demo_as3_ei.swf", "application/x-shockwave-flash")

        got_as3_ready = False
        got_flash_to_xml = False
        as3_deadline = time.time() + 4.0
        while time.time() < as3_deadline and not (got_as3_ready and got_flash_to_xml):
            try:
                t, rid, j, _ = recv_frame(conn, timeout=0.4)
            except socket.timeout:
                continue
            if t == MSG_JS_EVAL:
                sc = j.get("script", "")
                if "__flash__toXML" in sc and "function __flash__toXML" in sc:
                    got_flash_to_xml = True
                    send_frame(conn, MSG_JS_EVAL_REPLY, rid, {"ok": True, "result": {"t": "void"}})
                elif "onAS3Ready" in sc:
                    got_as3_ready = True
                    send_frame(conn, MSG_JS_EVAL_REPLY, rid, {"ok": True, "result": {"t": "string", "v": "<string>ACK</string>"}})
                else:
                    send_frame(conn, MSG_JS_EVAL_REPLY, rid, {"ok": True, "result": {"t": "string", "v": "<undefined/>"}})

        print(f"[INFO] AS3 signals: __flash__toXML={got_flash_to_xml}, onAS3Ready={got_as3_ready}")
        assert got_as3_ready and got_flash_to_xml, "Expected AS3 ExternalInterface init + onAS3Ready call!"
        print("[PASS] AS3 ExternalInterface.call('onAS3Ready') verified!")

        # Invoke AS3 pingFlash via CallFunction XML and verify nested TrampolineEval!
        call_xml = '<invoke name="pingFlash" returntype="javascript"><arguments><string>hello_tramp</string></arguments></invoke>'
        send_frame(conn, MSG_FLASH_INVOKE, 20, {
            "instanceId": "inst_as3",
            "method": "CallFunction",
            "args": [{"t": "string", "v": call_xml}],
        })
        trampoline_hit = False
        while True:
            t, rid, j, _ = recv_frame(conn, timeout=4.0)
            if t == MSG_TRAMPOLINE_EVAL and rid == 20:
                sc = j.get("script", "")
                eval_req_id = j["evalReqId"]
                print(f"[PASS] Received nested TrampolineEval during pingFlash: {sc[:90]}...")
                assert "jsEchoForTrampoline" in sc
                trampoline_hit = True
                send_frame(conn, MSG_TRAMPOLINE_EVAL_REPLY, eval_req_id, {
                    "ok": True,
                    "result": {"t": "string", "v": "<string>HELLO_TRAMP_OK</string>"},
                })
            elif t == MSG_FLASH_INVOKE_REPLY and rid == 20:
                val = j.get("result", {}).get("v", "")
                print(f"[PASS] pingFlash('hello_tramp') returned: {val!r}")
                assert trampoline_hit, "Trampoline was not exercised!"
                assert "FLASH_GOT[hello_tramp]_JS_BOUNCED[HELLO_TRAMP_OK]" in val, f"Unexpected return: {val}"
                break
            elif t == MSG_JS_EVAL:
                send_frame(conn, MSG_JS_EVAL_REPLY, rid, {"ok": True, "result": {"t": "void"}})

        send_frame(conn, MSG_DESTROY_INSTANCE, 0, {"instanceId": "inst_avm1"})
        send_frame(conn, MSG_DESTROY_INSTANCE, 0, {"instanceId": "inst_as3"})
        conn.close()
        print("\n=== ALL SMOKE TESTS PASSED ===")
    finally:
        srv.close()
        if os.path.exists(sock_path):
            os.unlink(sock_path)
        proc.terminate()
        try:
            _, stderr_out = proc.communicate(timeout=3)
            if stderr_out:
                print("--- Helper stderr ---")
                print(stderr_out.strip())
        except Exception:
            proc.kill()


if __name__ == "__main__":
    main()
