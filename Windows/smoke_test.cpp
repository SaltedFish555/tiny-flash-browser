#include <windows.h>
#include <objbase.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <atomic>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>
#include "PluginHost.h"
#include "SimpleJson.h"

using namespace tfb;

static std::vector<uint8_t> readBinFile(const std::string &path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return {};
    return std::vector<uint8_t>((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

static void streamBuf(const std::string &instId, const std::string &sid, const std::string &url,
                      const std::string &mime, const std::vector<uint8_t> &data, bool wantNotify, uint64_t nid) {
    std::string hdrs = "HTTP/1.1 200 OK\r\nContent-Type: " + mime +
                       "\r\nContent-Length: " + std::to_string(data.size()) + "\r\n\r\n";
    PluginHost::shared().deliverStreamOpen(instId, sid, url, mime, (uint32_t)data.size(), hdrs, wantNotify, nid);
    PluginHost::shared().deliverStreamData(instId, sid, data);
    PluginHost::shared().deliverStreamEnd(instId, sid, NPRES_DONE);
}

int main(int argc, char **argv) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    std::wstring pluginPath = (argc > 1) ? utf8ToWide(argv[1]) : PluginHost::findDefaultPluginDll();
    if (pluginPath.empty()) {
        std::fprintf(stderr, "[FAIL] No NPSWF64*.dll found\n");
        return 2;
    }
    std::printf("[INFO] Testing Windows NPAPI plugin: %s\n", wideToUtf8(pluginPath).c_str());

    auto avm1Swf = readBinFile("Tests/demo_interactive.swf");
    auto as3Swf  = readBinFile("Tests/demo_as3_ei.swf");
    auto sample  = readBinFile("Tests/sample_data.txt");
    if (avm1Swf.empty() || as3Swf.empty() || sample.empty()) {
        std::fprintf(stderr, "[FAIL] Missing Tests/demo_*.swf. Run python Tests/generate_test_swf.py first.\n");
        return 2;
    }

    std::atomic<bool> gotAvm1Boot{false};
    std::atomic<bool> gotSampleGetUrl{false};
    std::atomic<bool> gotSampleDone{false};
    std::atomic<bool> gotFlashToXml{false};
    std::atomic<bool> gotAs3Ready{false};

    HostBridgeCallbacks cb;
    cb.onFetchURL = [&](const std::string &instId, const std::string &url, const std::string &,
                        const std::string &, const std::string &, const std::vector<uint8_t> &, bool wantNotify, uint64_t nid) {
        if (url.find("sample_data.txt") != std::string::npos) {
            gotSampleGetUrl.store(true);
            streamBuf(instId, "st_sample", "http://127.0.0.1:8080/sample_data.txt", "text/plain", sample, wantNotify, nid);
        }
    };
    cb.onEvalJS = [&](const std::string &, const std::string &script, std::function<void(bool, const JsonValue &)> done) {
        if (script.find("avm1_boot") != std::string::npos) gotAvm1Boot.store(true);
        if (script.find("geturl_loaded") != std::string::npos) gotSampleDone.store(true);
        if (script.find("function __flash__toXML") != std::string::npos) gotFlashToXml.store(true);
        if (script.find("onAS3Ready") != std::string::npos) gotAs3Ready.store(true);
        JsonValue r = JsonValue::makeObject();
        r.obj["t"] = JsonValue::makeString("string");
        r.obj["v"] = JsonValue::makeString(script.find("onAS3Ready") != std::string::npos ? "<string>ACK</string>" : "<undefined/>");
        done(true, r);
    };
    cb.onGetCookies = [](const std::string &, const std::string &) { return "test_cookie=1"; };

    std::string err;
    if (!PluginHost::shared().start(pluginPath, nullptr, nullptr, cb, err)) {
        std::fprintf(stderr, "[FAIL] PluginHost::start failed: %s\n", err.c_str());
        return 1;
    }
    std::printf("[PASS] Loaded NPSWF64 DLL and completed NP_GetEntryPoints + NP_Initialize\n");

    // --- Test 1: AVM1 SWF ---
    bool ready1 = false;
    bool ok1 = false;
    JsonValue env1 = JsonValue::makeObject();
    env1.obj["href"] = JsonValue::makeString("http://127.0.0.1:8080/test_page.html");
    env1.obj["hostname"] = JsonValue::makeString("127.0.0.1");
    env1.obj["elementId"] = JsonValue::makeString("swfAvm1");
    FlashGeom g1{0, 0, 420, 240, 0, 0, 420, 240, true, 1.0};

    PluginHost::shared().createInstance(
        "inst_avm1",
        {{"src", "http://127.0.0.1:8080/demo_interactive.swf"}, {"id", "swfAvm1"}, {"name", "swfAvm1"}, {"allowScriptAccess", "always"}},
        "http://127.0.0.1:8080/test_page.html", env1, g1,
        [&](bool ok) { ok1 = ok; ready1 = true; });
    for (int i = 0; i < 100 && !ready1; i++) PluginHost::shared().pumpMessages(20);
    if (!ok1) { std::fprintf(stderr, "[FAIL] AVM1 createInstance failed\n"); return 1; }
    std::printf("[PASS] AVM1 NPP_New + HWND NPP_SetWindow succeeded\n");

    streamBuf("inst_avm1", "s_avm1", "http://127.0.0.1:8080/demo_interactive.swf", "application/x-shockwave-flash", avm1Swf, false, 0);

    for (int i = 0; i < 60 && !(gotAvm1Boot && gotSampleGetUrl && gotSampleDone); i++) PluginHost::shared().pumpMessages(50);
    std::printf("[INFO] AVM1 signals: boot=%d sample_geturl=%d sample_done=%d\n",
                (int)gotAvm1Boot.load(), (int)gotSampleGetUrl.load(), (int)gotSampleDone.load());
    if (!gotAvm1Boot || !gotSampleGetUrl) {
        std::fprintf(stderr, "[FAIL] Missing AVM1 boot or NPN_GetURL signals\n");
        PluginHost::shared().stop();
        return 1;
    }
    std::printf("[PASS] AVM1 executed bytecode + JS callback + NPN_GetURL stream proxy!\n");

    // Test JS -> AVM1 GetVariable
    JsonValue gvArgs = JsonValue::makeArray();
    JsonValue arg0 = JsonValue::makeObject();
    arg0.obj["t"] = JsonValue::makeString("string");
    arg0.obj["v"] = JsonValue::makeString("swfStatus");
    gvArgs.arr.push_back(arg0);
    std::string gvResp = PluginHost::shared().beginFlashInvoke("inst_avm1", "GetVariable", gvArgs);
    JsonValue gvJson;
    if (!parseJson(gvResp, gvJson) || !gvJson.getBool("ok") ||
        !gvJson.get("result") || gvJson.get("result")->getString("v") != "running_avm1_v8") {
        std::fprintf(stderr, "[FAIL] GetVariable unexpected: %s\n", gvResp.c_str());
        PluginHost::shared().stop();
        return 1;
    }
    std::printf("[PASS] JS -> AVM1 GetVariable('swfStatus') == 'running_avm1_v8'\n");

    // --- Test 2: AS3 ExternalInterface + Synchronous Trampoline ---
    bool ready2 = false;
    bool ok2 = false;
    JsonValue env2 = JsonValue::makeObject();
    env2.obj["href"] = JsonValue::makeString("http://127.0.0.1:8080/test_page.html");
    env2.obj["hostname"] = JsonValue::makeString("127.0.0.1");
    env2.obj["elementId"] = JsonValue::makeString("swfAs3");
    FlashGeom g2{0, 0, 420, 120, 0, 0, 420, 120, true, 1.0};

    PluginHost::shared().createInstance(
        "inst_as3",
        {{"src", "http://127.0.0.1:8080/demo_as3_ei.swf"}, {"id", "swfAs3"}, {"name", "swfAs3"}, {"allowScriptAccess", "always"}},
        "http://127.0.0.1:8080/test_page.html", env2, g2,
        [&](bool ok) { ok2 = ok; ready2 = true; });
    for (int i = 0; i < 100 && !ready2; i++) PluginHost::shared().pumpMessages(20);
    if (!ok2) { std::fprintf(stderr, "[FAIL] AS3 createInstance failed\n"); return 1; }

    streamBuf("inst_as3", "s_as3", "http://127.0.0.1:8080/demo_as3_ei.swf", "application/x-shockwave-flash", as3Swf, false, 0);

    for (int i = 0; i < 60 && !(gotFlashToXml && gotAs3Ready); i++) PluginHost::shared().pumpMessages(50);
    std::printf("[INFO] AS3 signals: __flash__toXML=%d onAS3Ready=%d\n",
                (int)gotFlashToXml.load(), (int)gotAs3Ready.load());
    if (!gotFlashToXml || !gotAs3Ready) {
        std::fprintf(stderr, "[FAIL] Missing AS3 ExternalInterface init or onAS3Ready\n");
        PluginHost::shared().stop();
        return 1;
    }
    std::printf("[PASS] AS3 ExternalInterface.call('onAS3Ready') verified!\n");

    // Verify NPObject hasMethod distinguishes real Flash methods vs jQuery properties
    bool hasPing = PluginHost::shared().hasFlashMethod("inst_as3", "pingFlash");
    bool hasFake = PluginHost::shared().hasFlashMethod("inst_as3", "jQuery16109999");
    std::printf("[INFO] hasMethod(pingFlash)=%d hasMethod(jQuery16109999)=%d\n", (int)hasPing, (int)hasFake);
    if (!hasPing || hasFake) {
        std::fprintf(stderr, "[FAIL] hasFlashMethod mismatch!\n");
        PluginHost::shared().stop();
        return 1;
    }
    std::printf("[PASS] Universal NPObject.hasMethod verified (zero jQuery conflict)!\n");

    // Verify synchronous CallFunction("pingFlash") -> nested TrampolineEval -> return value
    JsonValue cfArgs = JsonValue::makeArray();
    JsonValue cf0 = JsonValue::makeObject();
    cf0.obj["t"] = JsonValue::makeString("string");
    cf0.obj["v"] = JsonValue::makeString("<invoke name=\"pingFlash\" returntype=\"javascript\"><arguments><string>win_tramp</string></arguments></invoke>");
    cfArgs.arr.push_back(cf0);

    std::string resp = PluginHost::shared().beginFlashInvoke("inst_as3", "CallFunction", cfArgs);
    bool hitTrampoline = false;
    for (int guard = 0; guard < 16; guard++) {
        JsonValue pkt;
        if (!parseJson(resp, pkt)) break;
        if (pkt.get("trampolineEval")) {
            std::string sc = pkt.getString("trampolineEval");
            std::printf("[PASS] Received nested TrampolineEval: %.90s...\n", sc.c_str());
            if (sc.find("jsEchoForTrampoline") != std::string::npos) hitTrampoline = true;
            JsonValue bounce = JsonValue::makeObject();
            bounce.obj["t"] = JsonValue::makeString("string");
            bounce.obj["v"] = JsonValue::makeString("<string>WIN_TRAMP_OK</string>");
            resp = PluginHost::shared().continueTrampoline(
                (uint32_t)pkt.getNumber("callId"), (uint32_t)pkt.getNumber("evalReqId"), true, bounce);
        } else {
            break;
        }
    }

    JsonValue finalPkt;
    if (!hitTrampoline || !parseJson(resp, finalPkt) || !finalPkt.getBool("ok") ||
        !finalPkt.get("result") ||
        finalPkt.get("result")->getString("v").find("FLASH_GOT[win_tramp]_JS_BOUNCED[WIN_TRAMP_OK]") == std::string::npos) {
        std::fprintf(stderr, "[FAIL] Trampoline CallFunction failed: hit=%d resp=%s\n", (int)hitTrampoline, resp.c_str());
        PluginHost::shared().stop();
        return 1;
    }
    std::printf("[PASS] CallFunction('pingFlash') returned: %s\n", finalPkt.get("result")->getString("v").c_str());

    PluginHost::shared().stop();
    CoUninitialize();
    std::printf("\n=== ALL WINDOWS SMOKE TESTS PASSED ===\n");
    return 0;
}
