#pragma once

#include "npapi_win.h"
#include "SimpleJson.h"
#include <string>
#include <vector>
#include <map>
#include <mutex>
#include <condition_variable>
#include <functional>
#include <thread>
#include <atomic>
#include <memory>

namespace tfb {

struct FlashGeom {
    double x = 0, y = 0, width = 300, height = 200;
    double visX = 0, visY = 0, visWidth = 300, visHeight = 200;
    bool visible = true;
    double dpr = 1.0;
};

struct ActiveStreamWin {
    NPStream npStream{};
    std::string streamId;
    std::string url;
    std::string mimeType;
    std::string headers;
    uint16_t stype = NP_NORMAL;
    int32_t offset = 0;
    uint64_t notifyId = 0;
    void *notifyData = nullptr;
    bool wantNotify = false;
    bool closed = false;
    std::wstring tempFilePath;
    HANDLE tempFile = INVALID_HANDLE_VALUE;
};

struct PluginTimerWin {
    uint32_t timerId = 0;
    bool repeat = false;
    void (*callback)(NPP, uint32_t) = nullptr;
    std::string instanceId;
};

struct PluginInstanceWin {
    std::string instanceId;
    std::string pageURL;
    std::string userAgent;
    JsonValue envSnapshot;
    FlashGeom geom;
    NPP_t npp{};
    NPWindow npWindow{};
    HWND containerHwnd = nullptr;
    HWND pluginHwnd = nullptr;
    NPObject *windowObj = nullptr;
    NPObject *elementObj = nullptr;
    std::vector<NPObject *> hostProxies;
    bool destroyed = false;
    bool pendingDestroy = false;
    int pinCount = 0;
    bool headless = false;
    bool didSetWindow = false;
    bool isShown = false;
    int lastNpW = 0;
    int lastNpH = 0;

    std::map<std::string, ActiveStreamWin *> streams;
    std::map<uint64_t, std::pair<void *, std::string>> pendingNotifies;
    uint64_t nextNotifyId = 1;
};

struct HostBridgeCallbacks {
    // Request host to fetch GET/POST URL and stream back via deliverStream*
    std::function<void(const std::string &instId, const std::string &url, const std::string &baseURL,
                       const std::string &target, const std::string &method,
                       const std::vector<uint8_t> &postBody, bool wantNotify, uint64_t notifyId)> onFetchURL;

    // Async JS eval for non-trampoline Flash -> JS calls; callback must be invoked with (ok, encodedVariantJson)
    std::function<void(const std::string &instId, const std::string &script,
                       std::function<void(bool, const JsonValue &)> done)> onEvalJS;

    // Fetch cookies synchronously/async for NPN_GetValueForURL
    std::function<std::string(const std::string &instId, const std::string &url)> onGetCookies;

    // Status bar notification
    std::function<void(size_t activeCount)> onInstanceCountChanged;
};

class PluginHost {
public:
    static PluginHost &shared();

    bool start(const std::wstring &dllPath, HWND ownerMainHwnd, HWND webHostHwnd,
               const HostBridgeCallbacks &callbacks, std::string &errOut);
    void stop();

    void setManualHidden(bool hidden);
    bool isManualHidden() const { return manualHidden_.load(); }
    void syncAllWindowPositions(); // Call when main window moves/resizes/minimizes/restores
    void pumpMessages(DWORD maxMs); // Helper for headless smoke test loop

    // Lifecycle (async posted to PluginThread)
    void createInstance(const std::string &instanceId,
                        const std::map<std::string, std::string> &params,
                        const std::string &pageURL,
                        const JsonValue &envSnapshot,
                        const FlashGeom &geom,
                        std::function<void(bool ok)> onReady = nullptr);
    void updateGeometry(const std::string &instanceId, const FlashGeom &geom);
    void destroyInstance(const std::string &instanceId);
    void destroyAllInstances();

    // Stream delivery from NetworkProxy (safe to call from any thread)
    void deliverStreamOpen(const std::string &instanceId, const std::string &streamId,
                           const std::string &url, const std::string &mimeType,
                           uint32_t totalLen, const std::string &headers,
                           bool wantNotify, uint64_t notifyId);
    void deliverStreamData(const std::string &instanceId, const std::string &streamId,
                           std::vector<uint8_t> chunk);
    void deliverStreamEnd(const std::string &instanceId, const std::string &streamId, int16_t reason);
    void deliverURLNotify(const std::string &instanceId, uint64_t notifyId, const std::string &url, int16_t reason);

    // Synchronous JS -> Flash bridge (called from WebView2 UI thread inside ScriptDialogOpening)
    bool hasFlashMethod(const std::string &instanceId, const std::string &name);
    std::string beginFlashInvoke(const std::string &instanceId, const std::string &method, const JsonValue &argsArr);
    std::string continueTrampoline(uint32_t callId, uint32_t evalReqId, bool evalOk, const JsonValue &evalResult);

    // Internal callbacks used by NPRuntimeWin & NPNetscapeFuncs (always on PluginThread)
    bool evaluateJS(PluginInstanceWin *inst, const std::string &script, NPVariant *outResult);
    bool hostGetProperty(PluginInstanceWin *inst, const std::string &expr, const std::string &prop, NPVariant *result);
    bool hostSetProperty(PluginInstanceWin *inst, const std::string &expr, const std::string &prop, const NPVariant *val);
    bool hostInvoke(PluginInstanceWin *inst, const std::string &expr, const std::string &method,
                    const NPVariant *args, uint32_t argc, NPVariant *result);

    NPError handleNPNGetURL(PluginInstanceWin *inst, const std::string &url, const std::string &target,
                            void *notifyData, bool wantNotify);
    NPError handleNPNPostURL(PluginInstanceWin *inst, const std::string &url, const std::string &target,
                             const std::vector<uint8_t> &body, bool isFile, void *notifyData, bool wantNotify);
    std::string handleNPNGetCookies(PluginInstanceWin *inst, const std::string &url);
    uint32_t scheduleTimer(PluginInstanceWin *inst, uint32_t intervalMs, bool repeat, void (*cb)(NPP, uint32_t));
    void unscheduleTimer(uint32_t timerId);
    void scheduleAsyncCall(NPP npp, void (*func)(void *), void *userData);

    const NPPluginFuncs &pluginFuncs() const { return pluginFuncs_; }
    static std::wstring findDefaultPluginDll();
    static void setTraceStage(const char *stage);
    static const char *getTraceStage();
    static ULONGLONG getTraceStageMs();
    void dumpDebugState();

    // RAII guard for nested PeekMessage loops (evaluateJS / getCookiesSync) so NPAPI tasks &
    // instance destruction never re-enter or free an instance while NPSWF64.dll is on the stack.
    class ScopedNestedPump {
    public:
        explicit ScopedNestedPump(PluginHost &host, PluginInstanceWin *inst = nullptr);
        ~ScopedNestedPump();
        ScopedNestedPump(const ScopedNestedPump &) = delete;
        ScopedNestedPump &operator=(const ScopedNestedPump &) = delete;
    private:
        PluginHost &host_;
        PluginInstanceWin *inst_;
    };
    bool isInNestedPump() const { return nestedPumpDepth_ > 0 || !activeTrampolineStack_.empty(); }

private:
    PluginHost() = default;
    void postTask(std::function<void()> fn);
    void drainTasks();
    void scheduleDeferredDrainIfReady();
    void applyGeometryOnThread(PluginInstanceWin *inst);
    void destroyInstanceOnThread(const std::string &instanceId);
    void deliverURLNotifyOnThread(PluginInstanceWin *inst, uint64_t notifyId, const std::string &url, NPReason reason);

    // Same-thread Win32 Fiber trampoline session (zero cross-thread deadlocks!)
    struct TrampolineSession {
        uint32_t callId = 0;
        PluginHost *host = nullptr;
        std::string instanceId;
        std::string method;
        JsonValue argsArr;

        LPVOID callFiber = nullptr;
        bool finished = false;
        std::string uiPacketJson;      // Either {"trampolineEval":...} or {"done":true,...}
        uint32_t pendingEvalReqId = 0;
        bool evalReplyOk = false;
        JsonValue evalReplyVal;
    };
    static VOID WINAPI trampolineFiberProc(LPVOID param);

    static LRESULT CALLBACK msgWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    static LRESULT CALLBACK containerWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);

    HMODULE dll_ = nullptr;
    NPPluginFuncs pluginFuncs_{};
    NPNetscapeFuncs browserFuncs_{};
    NP_ShutdownFunc fnShutdown_ = nullptr;

    HWND ownerMainHwnd_ = nullptr;
    HWND webHostHwnd_ = nullptr;
    HWND msgHwnd_ = nullptr;
    HostBridgeCallbacks callbacks_;
    DWORD workerTid_ = 0;
    LPVOID mainFiber_ = nullptr;
    bool inDrainTasks_ = false;
    int nestedPumpDepth_ = 0;
    bool deferredDrain_ = false;
    std::atomic<bool> running_{false};
    std::atomic<bool> manualHidden_{false};

    std::mutex taskMu_;
    std::vector<std::function<void()>> taskQueue_;

    std::map<std::string, PluginInstanceWin *> instances_;
    std::map<UINT_PTR, PluginTimerWin> timers_;
    uint32_t nextTimerId_ = 1;

    std::map<uint32_t, std::shared_ptr<TrampolineSession>> sessions_;
    std::vector<uint32_t> activeTrampolineStack_;
    std::atomic<uint32_t> nextCallId_{1};
};

} // namespace tfb
