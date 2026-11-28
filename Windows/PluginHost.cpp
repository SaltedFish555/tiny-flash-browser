#include "PluginHost.h"
#include "NPRuntimeWin.h"
#include <objbase.h>
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>

namespace tfb {

static constexpr UINT WM_TFB_DRAIN_TASKS = WM_APP + 101;
static constexpr const char *kWinUserAgent =
    "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/120.0.0.0 Safari/537.36";

static std::atomic<const char *> gTraceStage{"init"};
static std::atomic<ULONGLONG> gTraceStageSince{0};

void PluginHost::setTraceStage(const char *stage) {
    gTraceStage.store(stage, std::memory_order_relaxed);
    gTraceStageSince.store(GetTickCount64(), std::memory_order_relaxed);
}
const char *PluginHost::getTraceStage() { return gTraceStage.load(std::memory_order_relaxed); }
ULONGLONG PluginHost::getTraceStageMs() {
    ULONGLONG s = gTraceStageSince.load(std::memory_order_relaxed);
    ULONGLONG now = GetTickCount64();
    return (s && now >= s) ? (now - s) : 0;
}

void PluginHost::dumpDebugState() {
    for (const auto &kv : instances_) {
        auto *inst = kv.second;
        if (!inst || !inst->containerHwnd) continue;
        RECT r{};
        GetWindowRect(inst->containerHwnd, &r);
        std::fprintf(stderr, "[WATCHDOG]   inst=%s vis=%d rect=(%ld,%ld)-(%ld,%ld) dpr=%.2f\n",
                     kv.first.c_str(), (int)IsWindowVisible(inst->containerHwnd),
                     r.left, r.top, r.right, r.bottom, inst->geom.dpr);
    }
}

static PluginInstanceWin *instFromNPP(NPP npp) {
    return (npp && npp->ndata) ? static_cast<PluginInstanceWin *>(npp->ndata) : nullptr;
}

static std::string extractOrigin(const std::string &url) {
    auto pos = url.find("://");
    if (pos == std::string::npos) return "null";
    auto slash = url.find('/', pos + 3);
    if (slash == std::string::npos) return url;
    return url.substr(0, slash);
}

#pragma mark - NPNetscapeFuncs C callbacks

static NPError npn_geturl(NPP npp, const char *url, const char *target) {
    auto *inst = instFromNPP(npp);
    if (!inst || !url) return NPERR_INVALID_PARAM;
    return PluginHost::shared().handleNPNGetURL(inst, url, target ? target : "", nullptr, false);
}

static NPError npn_geturlnotify(NPP npp, const char *url, const char *target, void *notifyData) {
    auto *inst = instFromNPP(npp);
    if (!inst || !url) return NPERR_INVALID_PARAM;
    return PluginHost::shared().handleNPNGetURL(inst, url, target ? target : "", notifyData, true);
}

static NPError npn_posturl(NPP npp, const char *url, const char *target, uint32_t len, const char *buf, NPBool file) {
    auto *inst = instFromNPP(npp);
    if (!inst || !url) return NPERR_INVALID_PARAM;
    std::vector<uint8_t> data;
    if (buf && len > 0) data.assign((const uint8_t *)buf, (const uint8_t *)buf + len);
    return PluginHost::shared().handleNPNPostURL(inst, url, target ? target : "", data, file != 0, nullptr, false);
}

static NPError npn_posturlnotify(NPP npp, const char *url, const char *target, uint32_t len, const char *buf, NPBool file, void *notifyData) {
    auto *inst = instFromNPP(npp);
    if (!inst || !url) return NPERR_INVALID_PARAM;
    std::vector<uint8_t> data;
    if (buf && len > 0) data.assign((const uint8_t *)buf, (const uint8_t *)buf + len);
    return PluginHost::shared().handleNPNPostURL(inst, url, target ? target : "", data, file != 0, notifyData, true);
}

static NPError npn_requestread(NPStream *, NPByteRange *) { return NPERR_STREAM_NOT_SEEKABLE; }
static NPError npn_newstream(NPP, NPMIMEType, const char *, NPStream **) { return NPERR_GENERIC_ERROR; }
static int32_t npn_write(NPP, NPStream *, int32_t, void *) { return 0; }
static NPError npn_destroystream(NPP, NPStream *, NPReason) { return NPERR_NO_ERROR; }
static void    npn_status(NPP, const char *) {}
static const char *npn_uagent(NPP npp) {
    auto *inst = instFromNPP(npp);
    return (inst && !inst->userAgent.empty()) ? inst->userAgent.c_str() : kWinUserAgent;
}
static void *npn_memalloc(uint32_t size) { return std::malloc(size > 0 ? size : 1); }
static void  npn_memfree(void *p) { std::free(p); }
static uint32_t npn_memflush(uint32_t) { return 0; }
static void  npn_reloadplugins(NPBool) {}
static void *npn_getjavaenv(void) { return nullptr; }
static void *npn_getjavapeer(NPP) { return nullptr; }

static NPError npn_getvalue(NPP npp, NPNVariable variable, void *value) {
    if (!value) return NPERR_INVALID_PARAM;
    auto *inst = instFromNPP(npp);
    switch ((int)variable) {
        case NPNVjavascriptEnabledBool:
        case 4:
        case NPNVasdEnabledBool:
            *(NPBool *)value = 1;
            return NPERR_NO_ERROR;
        case NPNVSupportsWindowless:
            // Windowed HWND mode gives hardware D3D/GDI + native mouse/key/IME for free
            *(NPBool *)value = 0;
            return NPERR_NO_ERROR;
        case NPNVprivateModeBool:
        case NPNVisOfflineBool:
            *(NPBool *)value = 0;
            return NPERR_NO_ERROR;
        case NPNVnetscapeWindow:
            *(void **)value = inst ? (void *)inst->pluginHwnd : nullptr;
            return NPERR_NO_ERROR;
        case NPNVWindowNPObject:
            if (inst) {
                if (!inst->windowObj) inst->windowObj = NPRuntimeWin::createHostProxy(inst, "window");
                *(NPObject **)value = NPRuntimeWin::retainObject(inst->windowObj);
                return NPERR_NO_ERROR;
            }
            return NPERR_GENERIC_ERROR;
        case NPNVPluginElementNPObject:
            if (inst) {
                if (!inst->elementObj) {
                    std::string elId = inst->envSnapshot.getString("elementId", inst->instanceId);
                    inst->elementObj = NPRuntimeWin::createHostProxy(
                        inst, "window.__macflashGetEl(" + JsonValue::escapeString(elId) + ")");
                }
                *(NPObject **)value = NPRuntimeWin::retainObject(inst->elementObj);
                return NPERR_NO_ERROR;
            }
            return NPERR_GENERIC_ERROR;
        case NPNVdocumentOrigin: {
            std::string origin = inst ? extractOrigin(inst->pageURL) : "null";
            char *buf = (char *)npn_memalloc((uint32_t)origin.size() + 1);
            std::memcpy(buf, origin.c_str(), origin.size() + 1);
            *(char **)value = buf;
            return NPERR_NO_ERROR;
        }
        default:
            return NPERR_GENERIC_ERROR;
    }
}

static NPError npn_setvalue(NPP, NPPVariable, void *) { return NPERR_NO_ERROR; }
static void npn_invalidaterect(NPP npp, NPRect *r) {
    auto *inst = instFromNPP(npp);
    if (inst && inst->pluginHwnd) {
        if (r) {
            RECT rc{r->left, r->top, r->right, r->bottom};
            InvalidateRect(inst->pluginHwnd, &rc, FALSE);
        } else {
            InvalidateRect(inst->pluginHwnd, nullptr, FALSE);
        }
    }
}
static void npn_invalidateregion(NPP npp, NPRegion) { npn_invalidaterect(npp, nullptr); }
static void npn_forceredraw(NPP npp) {
    auto *inst = instFromNPP(npp);
    if (inst && inst->pluginHwnd) UpdateWindow(inst->pluginHwnd);
}
static void npn_pushpopups(NPP, NPBool) {}
static void npn_poppopups(NPP) {}
static void npn_asynccall(NPP npp, void (*func)(void *), void *userData) {
    if (func) PluginHost::shared().scheduleAsyncCall(npp, func, userData);
}
static NPError npn_getvalueforurl(NPP npp, NPNURLVariable var, const char *url, char **val, uint32_t *len) {
    if (!val || !len) return NPERR_INVALID_PARAM;
    *val = nullptr;
    *len = 0;
    if (var != NPNURLVCookie || !url) return NPERR_GENERIC_ERROR;
    auto *inst = instFromNPP(npp);
    if (!inst) return NPERR_GENERIC_ERROR;
    std::string cookies = PluginHost::shared().handleNPNGetCookies(inst, url);
    char *buf = (char *)npn_memalloc((uint32_t)cookies.size() + 1);
    if (!cookies.empty()) std::memcpy(buf, cookies.data(), cookies.size());
    buf[cookies.size()] = '\0';
    *val = buf;
    *len = (uint32_t)cookies.size();
    return NPERR_NO_ERROR;
}
static NPError npn_setvalueforurl(NPP, NPNURLVariable, const char *, const char *, uint32_t) { return NPERR_NO_ERROR; }
static NPError npn_getauthinfo(NPP, const char *, const char *, int32_t, const char *, const char *, char **, uint32_t *, char **, uint32_t *) { return NPERR_GENERIC_ERROR; }
static uint32_t npn_scheduletimer(NPP npp, uint32_t interval, NPBool repeat, void (*cb)(NPP, uint32_t)) {
    auto *inst = instFromNPP(npp);
    return (inst && cb) ? PluginHost::shared().scheduleTimer(inst, interval, repeat != 0, cb) : 0;
}
static void npn_unscheduletimer(NPP, uint32_t tid) { PluginHost::shared().unscheduleTimer(tid); }
static NPError npn_popupmenu(NPP, void *) { return NPERR_GENERIC_ERROR; }
static NPBool npn_convertpoint(NPP, double sx, double sy, int, double *dx, double *dy, int) {
    if (dx) *dx = sx;
    if (dy) *dy = sy;
    return 1;
}
static NPBool npn_handleevent(NPP, void *, NPBool h) { return h; }
static NPBool npn_unfocus(NPP, uint32_t) { return 1; }
static void npn_redirectresp(NPP, void *, NPBool) {}
static NPError npn_initasync(NPP, void *, uint32_t, void *, void *) { return NPERR_GENERIC_ERROR; }
static NPError npn_finasync(NPP, void *) { return NPERR_GENERIC_ERROR; }
static void npn_setasync(NPP, void *, NPRect *) {}

#pragma mark - PluginHost Lifecycle & Thread

PluginHost &PluginHost::shared() {
    static PluginHost g;
    return g;
}

std::wstring PluginHost::findDefaultPluginDll() {
    wchar_t exePath[MAX_PATH]{};
    GetModuleFileNameW(nullptr, exePath, MAX_PATH);
    std::wstring exeDir = exePath;
    auto slash = exeDir.find_last_of(L"\\/");
    if (slash != std::wstring::npos) exeDir = exeDir.substr(0, slash);

    wchar_t cwd[MAX_PATH]{};
    GetCurrentDirectoryW(MAX_PATH, cwd);

    std::vector<std::wstring> dirs = {
        exeDir,
        exeDir + L"\\plugins",
        exeDir + L"\\..",
        std::wstring(cwd),
        std::wstring(cwd) + L"\\plugins",
        L"C:\\Windows\\System32\\Macromed\\Flash"
    };
    for (const auto &d : dirs) {
        WIN32_FIND_DATAW fd{};
        HANDLE h = FindFirstFileW((d + L"\\NPSWF64*.dll").c_str(), &fd);
        if (h != INVALID_HANDLE_VALUE) {
            FindClose(h);
            return d + L"\\" + fd.cFileName;
        }
    }
    return L"";
}

bool PluginHost::start(const std::wstring &dllPath, HWND ownerMainHwnd, HWND webHostHwnd,
                       const HostBridgeCallbacks &callbacks, std::string &errOut) {
    if (running_.load()) return true;
    ownerMainHwnd_ = ownerMainHwnd;
    webHostHwnd_ = webHostHwnd;
    callbacks_ = callbacks;
    workerTid_ = GetCurrentThreadId();
    mainFiber_ = IsThreadAFiber() ? GetCurrentFiber() : ConvertThreadToFiber(nullptr);

    HINSTANCE hInst = GetModuleHandleW(nullptr);
    WNDCLASSEXW mc{};
    mc.cbSize = sizeof(mc);
    mc.lpfnWndProc = msgWndProc;
    mc.hInstance = hInst;
    mc.lpszClassName = L"TinyFlashMsgWindow";
    RegisterClassExW(&mc);

    WNDCLASSEXW cc{};
    cc.cbSize = sizeof(cc);
    cc.style = CS_DBLCLKS;
    cc.lpfnWndProc = containerWndProc;
    cc.hInstance = hInst;
    cc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    cc.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
    cc.lpszClassName = L"TinyFlashContainerWindow";
    RegisterClassExW(&cc);

    msgHwnd_ = CreateWindowExW(0, L"TinyFlashMsgWindow", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, hInst, nullptr);

    dll_ = LoadLibraryW(dllPath.c_str());
    if (!dll_) {
        errOut = "LoadLibrary failed (" + std::to_string(GetLastError()) + "): " + wideToUtf8(dllPath);
        if (msgHwnd_) { DestroyWindow(msgHwnd_); msgHwnd_ = nullptr; }
        return false;
    }

    auto fnInit = (NP_InitializeFunc)GetProcAddress(dll_, "NP_Initialize");
    auto fnGetEP = (NP_GetEntryPointsFunc)GetProcAddress(dll_, "NP_GetEntryPoints");
    fnShutdown_ = (NP_ShutdownFunc)GetProcAddress(dll_, "NP_Shutdown");
    if (!fnInit || !fnGetEP) {
        errOut = "DLL does not export NP_Initialize / NP_GetEntryPoints";
        FreeLibrary(dll_);
        dll_ = nullptr;
        if (msgHwnd_) { DestroyWindow(msgHwnd_); msgHwnd_ = nullptr; }
        return false;
    }

    std::memset(&browserFuncs_, 0, sizeof(browserFuncs_));
    browserFuncs_.size = sizeof(browserFuncs_);
    browserFuncs_.version = (NP_VERSION_MAJOR << 8) | NP_VERSION_MINOR;
    browserFuncs_.geturl = npn_geturl;
    browserFuncs_.posturl = npn_posturl;
    browserFuncs_.requestread = npn_requestread;
    browserFuncs_.newstream = npn_newstream;
    browserFuncs_.write = npn_write;
    browserFuncs_.destroystream = npn_destroystream;
    browserFuncs_.status = npn_status;
    browserFuncs_.uagent = npn_uagent;
    browserFuncs_.memalloc = npn_memalloc;
    browserFuncs_.memfree = npn_memfree;
    browserFuncs_.memflush = npn_memflush;
    browserFuncs_.reloadplugins = npn_reloadplugins;
    browserFuncs_.getJavaEnv = npn_getjavaenv;
    browserFuncs_.getJavaPeer = npn_getjavapeer;
    browserFuncs_.geturlnotify = npn_geturlnotify;
    browserFuncs_.posturlnotify = npn_posturlnotify;
    browserFuncs_.getvalue = npn_getvalue;
    browserFuncs_.setvalue = npn_setvalue;
    browserFuncs_.invalidaterect = npn_invalidaterect;
    browserFuncs_.invalidateregion = npn_invalidateregion;
    browserFuncs_.forceredraw = npn_forceredraw;
    browserFuncs_.pushpopupsenabledstate = npn_pushpopups;
    browserFuncs_.poppopupsenabledstate = npn_poppopups;
    browserFuncs_.pluginthreadasynccall = npn_asynccall;
    browserFuncs_.getvalueforurl = npn_getvalueforurl;
    browserFuncs_.setvalueforurl = npn_setvalueforurl;
    browserFuncs_.getauthenticationinfo = npn_getauthinfo;
    browserFuncs_.scheduletimer = npn_scheduletimer;
    browserFuncs_.unscheduletimer = npn_unscheduletimer;
    browserFuncs_.popupcontextmenu = npn_popupmenu;
    browserFuncs_.convertpoint = npn_convertpoint;
    browserFuncs_.handleevent = npn_handleevent;
    browserFuncs_.unfocusinstance = npn_unfocus;
    browserFuncs_.urlredirectresponse = npn_redirectresp;
    browserFuncs_.initasyncsurface = npn_initasync;
    browserFuncs_.finalizeasyncsurface = npn_finasync;
    browserFuncs_.setcurrentasyncsurface = npn_setasync;
    NPRuntimeWin::populateNetscapeFuncs(&browserFuncs_);

    std::memset(&pluginFuncs_, 0, sizeof(pluginFuncs_));
    pluginFuncs_.size = sizeof(pluginFuncs_);

    NPError e1 = fnGetEP(&pluginFuncs_);
    NPError e2 = fnInit(&browserFuncs_);
    if (e1 != NPERR_NO_ERROR || e2 != NPERR_NO_ERROR) {
        errOut = "NP_GetEntryPoints=" + std::to_string(e1) + " NP_Initialize=" + std::to_string(e2);
        FreeLibrary(dll_);
        dll_ = nullptr;
        if (msgHwnd_) { DestroyWindow(msgHwnd_); msgHwnd_ = nullptr; }
        return false;
    }

    running_.store(true);
    return true;
}

void PluginHost::stop() {
    if (!running_.load()) return;
    running_.store(false);
    for (auto &kv : sessions_) {
        if (kv.second && kv.second->callFiber) {
            DeleteFiber(kv.second->callFiber);
            kv.second->callFiber = nullptr;
        }
    }
    sessions_.clear();
    activeTrampolineStack_.clear();
    destroyAllInstances();
    if (fnShutdown_) fnShutdown_();
    if (msgHwnd_) { DestroyWindow(msgHwnd_); msgHwnd_ = nullptr; }
    if (dll_) { FreeLibrary(dll_); dll_ = nullptr; }
}

void PluginHost::pumpMessages(DWORD maxMs) {
    ULONGLONG deadline = GetTickCount64() + maxMs;
    while (true) {
        MSG m;
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
        ULONGLONG now = GetTickCount64();
        if (now >= deadline) break;
        DWORD rem = (DWORD)std::min<ULONGLONG>(15, deadline - now);
        MsgWaitForMultipleObjects(0, nullptr, FALSE, rem, QS_ALLINPUT);
    }
}

PluginHost::ScopedNestedPump::ScopedNestedPump(PluginHost &host, PluginInstanceWin *inst)
    : host_(host), inst_(inst) {
    host_.nestedPumpDepth_++;
    if (inst_) inst_->pinCount++;
}

PluginHost::ScopedNestedPump::~ScopedNestedPump() {
    if (inst_ && inst_->pinCount > 0) inst_->pinCount--;
    if (host_.nestedPumpDepth_ > 0) host_.nestedPumpDepth_--;
    host_.scheduleDeferredDrainIfReady();
}

void PluginHost::scheduleDeferredDrainIfReady() {
    if (nestedPumpDepth_ > 0 || !activeTrampolineStack_.empty() || !msgHwnd_) return;
    bool needDrain = deferredDrain_;
    if (!needDrain) {
        std::lock_guard<std::mutex> lk(taskMu_);
        needDrain = !taskQueue_.empty();
    }
    if (needDrain) {
        deferredDrain_ = false;
        PostMessageW(msgHwnd_, WM_TFB_DRAIN_TASKS, 0, 0);
    }
}

LRESULT CALLBACK PluginHost::msgWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_TFB_DRAIN_TASKS) {
        auto &self = PluginHost::shared();
        if (self.nestedPumpDepth_ > 0 || !self.activeTrampolineStack_.empty()) {
            self.deferredDrain_ = true;
            return 0;
        }
        self.drainTasks();
        return 0;
    }
    if (msg == WM_TIMER) {
        auto &self = PluginHost::shared();
        auto it = self.timers_.find((UINT_PTR)wp);
        if (it != self.timers_.end()) {
            auto t = it->second;
            if (self.nestedPumpDepth_ > 0 || !self.activeTrampolineStack_.empty()) {
                if (!t.repeat) {
                    KillTimer(hwnd, (UINT_PTR)wp);
                    self.timers_.erase(it);
                    std::string instId = t.instanceId;
                    auto cb = t.callback;
                    uint32_t tid = t.timerId;
                    self.postTask([&self, instId, cb, tid]() {
                        auto iit = self.instances_.find(instId);
                        if (iit != self.instances_.end() && !iit->second->destroyed && !iit->second->pendingDestroy && cb) {
                            cb(&iit->second->npp, tid);
                        }
                    });
                }
                return 0;
            }
            if (!t.repeat) {
                KillTimer(hwnd, (UINT_PTR)wp);
                self.timers_.erase(it);
            }
            auto iit = self.instances_.find(t.instanceId);
            if (iit != self.instances_.end() && !iit->second->destroyed && !iit->second->pendingDestroy && t.callback) {
                t.callback(&iit->second->npp, t.timerId);
            }
        }
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT CALLBACK PluginHost::containerWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_ERASEBKGND) return 1;
    return DefWindowProcW(hwnd, msg, wp, lp);
}

void PluginHost::postTask(std::function<void()> fn) {
    if (!running_.load()) return;
    {
        std::lock_guard<std::mutex> lk(taskMu_);
        taskQueue_.push_back(std::move(fn));
    }
    if (nestedPumpDepth_ > 0 || !activeTrampolineStack_.empty()) {
        deferredDrain_ = true;
    } else if (msgHwnd_) {
        PostMessageW(msgHwnd_, WM_TFB_DRAIN_TASKS, 0, 0);
    }
}

void PluginHost::drainTasks() {
    if (inDrainTasks_) return;
    if (nestedPumpDepth_ > 0 || !activeTrampolineStack_.empty()) {
        deferredDrain_ = true;
        return;
    }
    inDrainTasks_ = true;
    while (true) {
        if (nestedPumpDepth_ > 0 || !activeTrampolineStack_.empty()) {
            deferredDrain_ = true;
            break;
        }
        std::vector<std::function<void()>> batch;
        {
            std::lock_guard<std::mutex> lk(taskMu_);
            if (taskQueue_.empty()) break;
            batch.swap(taskQueue_);
        }
        for (size_t i = 0; i < batch.size(); i++) {
            if (nestedPumpDepth_ > 0 || !activeTrampolineStack_.empty()) {
                std::lock_guard<std::mutex> lk(taskMu_);
                taskQueue_.insert(taskQueue_.begin(),
                                  std::make_move_iterator(batch.begin() + i),
                                  std::make_move_iterator(batch.end()));
                deferredDrain_ = true;
                break;
            }
            batch[i]();
        }
    }
    inDrainTasks_ = false;
}

#pragma mark - Instance Lifecycle & Win32 Geometry

void PluginHost::createInstance(const std::string &instanceId,
                                const std::map<std::string, std::string> &params,
                                const std::string &pageURL,
                                const JsonValue &envSnapshot,
                                const FlashGeom &geom,
                                std::function<void(bool)> onReady) {
    postTask([this, instanceId, params, pageURL, envSnapshot, geom, onReady]() {
        if (instances_.count(instanceId)) destroyInstanceOnThread(instanceId);

        auto *inst = new PluginInstanceWin();
        inst->instanceId = instanceId;
        inst->pageURL = pageURL;
        inst->envSnapshot = envSnapshot;
        inst->userAgent = envSnapshot.getString("userAgent", kWinUserAgent);
        inst->geom = geom;
        inst->headless = (ownerMainHwnd_ == nullptr);
        inst->npp.ndata = inst;

        HINSTANCE hInst = GetModuleHandleW(nullptr);
        if (inst->headless) {
            inst->containerHwnd = CreateWindowExW(0, L"TinyFlashContainerWindow", L"",
                                                  WS_POPUP | WS_CLIPCHILDREN, 0, 0,
                                                  (int)std::max(1.0, geom.width), (int)std::max(1.0, geom.height),
                                                  nullptr, nullptr, hInst, nullptr);
        } else {
            // Owned WS_POPUP stays strictly above WebView2 without covering other desktop apps
            inst->containerHwnd = CreateWindowExW(WS_EX_TOOLWINDOW, L"TinyFlashContainerWindow", L"",
                                                  WS_POPUP | WS_CLIPCHILDREN | WS_CLIPSIBLINGS,
                                                  0, 0, 1, 1, ownerMainHwnd_, nullptr, hInst, nullptr);
        }
        inst->pluginHwnd = CreateWindowExW(0, L"TinyFlashContainerWindow", L"",
                                           WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN | WS_CLIPSIBLINGS,
                                           0, 0, (int)std::max(1.0, geom.width), (int)std::max(1.0, geom.height),
                                           inst->containerHwnd, nullptr, hInst, nullptr);

        auto merged = params;
        if (!merged.count("type")) merged["type"] = "application/x-shockwave-flash";
        merged["wmode"] = "window"; // Force native HWND rendering for zero-copy hardware acceleration
        if (!merged.count("allowScriptAccess") && !merged.count("allowscriptaccess")) {
            merged["allowScriptAccess"] = "always";
        }

        std::vector<char *> argn, argv;
        for (const auto &kv : merged) {
            argn.push_back(_strdup(kv.first.c_str()));
            argv.push_back(_strdup(kv.second.c_str()));
        }

        NPError err = pluginFuncs_.newp((char *)"application/x-shockwave-flash", &inst->npp, NP_EMBED,
                                        (int16_t)argn.size(), argn.data(), argv.data(), nullptr);
        for (char *p : argn) std::free(p);
        for (char *p : argv) std::free(p);

        if (err != NPERR_NO_ERROR) {
            std::fprintf(stderr, "[NPAPI][ERROR] NPP_New failed for %s: err=%d\n", instanceId.c_str(), (int)err);
            DestroyWindow(inst->pluginHwnd);
            DestroyWindow(inst->containerHwnd);
            delete inst;
            if (onReady) onReady(false);
            return;
        }
        std::fprintf(stderr, "[NPAPI] NPP_New OK for %s\n", instanceId.c_str());

        instances_[instanceId] = inst;
        applyGeometryOnThread(inst);
        if (callbacks_.onInstanceCountChanged) callbacks_.onInstanceCountChanged(instances_.size());
        if (onReady) onReady(true);
    });
}

void PluginHost::applyGeometryOnThread(PluginInstanceWin *inst) {
    if (!inst || inst->destroyed || inst->pendingDestroy) return;
    double dpr = inst->geom.dpr > 0 ? inst->geom.dpr : 1.0;
    int fullW = std::max(1, (int)std::llround(inst->geom.width * dpr));
    int fullH = std::max(1, (int)std::llround(inst->geom.height * dpr));

    if (!inst->headless && webHostHwnd_) {
        bool mainVis = IsWindowVisible(ownerMainHwnd_) != 0;
        bool mainIconic = IsIconic(ownerMainHwnd_) != 0;
        bool mainVisible = mainVis && !mainIconic;
        bool show = mainVisible && !manualHidden_.load() && inst->geom.visible &&
                    inst->geom.visWidth > 0 && inst->geom.visHeight > 0;
        if (!show) {
            if (std::getenv("MACFLASH_DEBUG")) {
                std::fprintf(stderr, "[GEOM][HIDE] %s mainVis=%d iconic=%d manHide=%d geomVis=%d vis=(%.0fx%.0f)\n",
                             inst->instanceId.c_str(), (int)mainVis, (int)mainIconic,
                             (int)manualHidden_.load(), (int)inst->geom.visible,
                             inst->geom.visWidth, inst->geom.visHeight);
            }
            if (inst->isShown) {
                ShowWindow(inst->containerHwnd, SW_HIDE);
                inst->isShown = false;
            }
        } else {
            POINT origin{0, 0};
            ClientToScreen(webHostHwnd_, &origin);
            int vx = origin.x + (int)std::llround(inst->geom.visX * dpr);
            int vy = origin.y + (int)std::llround(inst->geom.visY * dpr);
            int vw = std::max(1, (int)std::llround(inst->geom.visWidth * dpr));
            int vh = std::max(1, (int)std::llround(inst->geom.visHeight * dpr));
            int offX = (int)std::llround((inst->geom.visX - inst->geom.x) * dpr);
            int offY = (int)std::llround((inst->geom.visY - inst->geom.y) * dpr);

            // Never touch Z-order (SWP_NOZORDER | SWP_NOOWNERZORDER): same-thread owned WS_POPUP
            // is automatically kept strictly above ownerMainHwnd_ and below other foreground apps.
            SetWindowPos(inst->containerHwnd, nullptr, vx, vy, vw, vh,
                         SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
            SetWindowPos(inst->pluginHwnd, nullptr, -offX, -offY, fullW, fullH,
                         SWP_NOZORDER | SWP_NOACTIVATE);
            if (!inst->isShown) {
                ShowWindow(inst->containerHwnd, SW_SHOWNOACTIVATE);
                inst->isShown = true;
            }
            if (std::getenv("MACFLASH_DEBUG")) {
                std::fprintf(stderr, "[GEOM] %s screen=(%d,%d %dx%d) full=(%dx%d) dpr=%.2f\n",
                             inst->instanceId.c_str(), vx, vy, vw, vh, fullW, fullH, dpr);
            }
        }
    } else {
        SetWindowPos(inst->pluginHwnd, nullptr, 0, 0, fullW, fullH, SWP_NOZORDER | SWP_NOACTIVATE);
    }

    if (!inst->didSetWindow || inst->lastNpW != fullW || inst->lastNpH != fullH) {
        std::memset(&inst->npWindow, 0, sizeof(inst->npWindow));
        inst->npWindow.window = (void *)inst->pluginHwnd;
        inst->npWindow.x = 0;
        inst->npWindow.y = 0;
        inst->npWindow.width = (uint32_t)fullW;
        inst->npWindow.height = (uint32_t)fullH;
        inst->npWindow.clipRect = {0, 0, (uint16_t)std::min(65535, fullH), (uint16_t)std::min(65535, fullW)};
        inst->npWindow.type = NPWindowTypeWindow;

        if (pluginFuncs_.setwindow) {
            pluginFuncs_.setwindow(&inst->npp, &inst->npWindow);
        }
        inst->didSetWindow = true;
        inst->lastNpW = fullW;
        inst->lastNpH = fullH;
    }
}

void PluginHost::updateGeometry(const std::string &instanceId, const FlashGeom &geom) {
    if (GetCurrentThreadId() == workerTid_ && nestedPumpDepth_ == 0 && activeTrampolineStack_.empty()) {
        auto it = instances_.find(instanceId);
        if (it == instances_.end() || it->second->destroyed || it->second->pendingDestroy) return;
        it->second->geom = geom;
        applyGeometryOnThread(it->second);
        return;
    }
    postTask([this, instanceId, geom]() {
        auto it = instances_.find(instanceId);
        if (it == instances_.end() || it->second->destroyed || it->second->pendingDestroy) return;
        it->second->geom = geom;
        applyGeometryOnThread(it->second);
    });
}

void PluginHost::setManualHidden(bool hidden) {
    manualHidden_.store(hidden);
    syncAllWindowPositions();
}

void PluginHost::syncAllWindowPositions() {
    if (!running_.load()) return;
    if (GetCurrentThreadId() == workerTid_ && nestedPumpDepth_ == 0 && activeTrampolineStack_.empty()) {
        std::vector<std::string> ids;
        ids.reserve(instances_.size());
        for (auto &kv : instances_) ids.push_back(kv.first);
        for (const auto &id : ids) {
            auto it = instances_.find(id);
            if (it != instances_.end()) applyGeometryOnThread(it->second);
        }
        return;
    }
    postTask([this]() {
        std::vector<std::string> ids;
        ids.reserve(instances_.size());
        for (auto &kv : instances_) ids.push_back(kv.first);
        for (const auto &id : ids) {
            auto it = instances_.find(id);
            if (it != instances_.end()) applyGeometryOnThread(it->second);
        }
    });
}

void PluginHost::destroyInstance(const std::string &instanceId) {
    if (GetCurrentThreadId() == workerTid_) {
        auto it = instances_.find(instanceId);
        if (it != instances_.end() && it->second) {
            it->second->pendingDestroy = true;
        }
    }
    postTask([this, instanceId]() { destroyInstanceOnThread(instanceId); });
}

void PluginHost::destroyAllInstances() {
    if (GetCurrentThreadId() == workerTid_ && nestedPumpDepth_ == 0 && activeTrampolineStack_.empty()) {
        std::vector<std::string> ids;
        for (auto &kv : instances_) ids.push_back(kv.first);
        for (const auto &id : ids) destroyInstanceOnThread(id);
    } else {
        if (GetCurrentThreadId() == workerTid_) {
            for (auto &kv : instances_) {
                if (kv.second) kv.second->pendingDestroy = true;
            }
        }
        postTask([this]() { destroyAllInstances(); });
    }
}

void PluginHost::destroyInstanceOnThread(const std::string &instanceId) {
    auto it = instances_.find(instanceId);
    if (it == instances_.end()) return;
    PluginInstanceWin *inst = it->second;
    if (nestedPumpDepth_ > 0 || !activeTrampolineStack_.empty() || inst->pinCount > 0) {
        inst->pendingDestroy = true;
        postTask([this, instanceId]() { destroyInstanceOnThread(instanceId); });
        return;
    }
    inst->destroyed = true;
    inst->pendingDestroy = true;
    instances_.erase(it); // Erase first so no reentrant call can double-destroy

    for (auto tit = timers_.begin(); tit != timers_.end(); ) {
        if (tit->second.instanceId == instanceId) {
            if (msgHwnd_) KillTimer(msgHwnd_, tit->first);
            tit = timers_.erase(tit);
        } else {
            ++tit;
        }
    }

    for (auto sit = sessions_.begin(); sit != sessions_.end(); ) {
        if (sit->second && sit->second->instanceId == instanceId) {
            if (sit->second->callFiber) {
                DeleteFiber(sit->second->callFiber);
                sit->second->callFiber = nullptr;
            }
            sit = sessions_.erase(sit);
        } else {
            ++sit;
        }
    }

    auto streams = std::move(inst->streams);
    inst->streams.clear();
    for (auto &skv : streams) {
        ActiveStreamWin *st = skv.second;
        if (!st->closed && pluginFuncs_.destroystream) {
            pluginFuncs_.destroystream(&inst->npp, &st->npStream, NPRES_USER_BREAK);
        }
        if (st->tempFile != INVALID_HANDLE_VALUE) CloseHandle(st->tempFile);
        if (!st->tempFilePath.empty()) DeleteFileW(st->tempFilePath.c_str());
        delete st;
    }

    if (pluginFuncs_.destroy && inst->npp.pdata) {
        NPSavedData *saved = nullptr;
        pluginFuncs_.destroy(&inst->npp, &saved);
        inst->npp.pdata = nullptr;
    }

    auto proxies = std::move(inst->hostProxies);
    inst->hostProxies.clear();
    for (NPObject *p : proxies) NPRuntimeWin::invalidateHostProxy(p);
    if (inst->windowObj) { NPRuntimeWin::releaseObject(inst->windowObj); inst->windowObj = nullptr; }
    if (inst->elementObj) { NPRuntimeWin::releaseObject(inst->elementObj); inst->elementObj = nullptr; }

    if (inst->pluginHwnd) { DestroyWindow(inst->pluginHwnd); inst->pluginHwnd = nullptr; }
    if (inst->containerHwnd) { DestroyWindow(inst->containerHwnd); inst->containerHwnd = nullptr; }

    inst->npp.ndata = nullptr;
    delete inst;
    if (callbacks_.onInstanceCountChanged) callbacks_.onInstanceCountChanged(instances_.size());
}

#pragma mark - Stream Delivery & NPN_GetURL/PostURL

void PluginHost::deliverURLNotifyOnThread(PluginInstanceWin *inst, uint64_t notifyId, const std::string &url, NPReason reason) {
    if (!inst || inst->destroyed || inst->pendingDestroy) return;
    auto it = inst->pendingNotifies.find(notifyId);
    if (it == inst->pendingNotifies.end()) return;
    void *ndata = it->second.first;
    std::string finalUrl = url.empty() ? it->second.second : url;
    inst->pendingNotifies.erase(it);
    if (pluginFuncs_.urlnotify) {
        pluginFuncs_.urlnotify(&inst->npp, finalUrl.c_str(), reason, ndata);
    }
}

NPError PluginHost::handleNPNGetURL(PluginInstanceWin *inst, const std::string &url, const std::string &target,
                                    void *notifyData, bool wantNotify) {
    if (!inst || inst->destroyed || inst->pendingDestroy) return NPERR_INVALID_INSTANCE_ERROR;
    std::string lower = url.substr(0, 11);
    std::transform(lower.begin(), lower.end(), lower.begin(), ::tolower);
    if (lower == "javascript:") {
        std::string script = url.substr(11);
        evaluateJS(inst, script, nullptr);
        if (wantNotify && pluginFuncs_.urlnotify) {
            std::string instId = inst->instanceId;
            postTask([this, instId, url, notifyData]() {
                auto it = instances_.find(instId);
                if (it != instances_.end() && !it->second->destroyed && !it->second->pendingDestroy && pluginFuncs_.urlnotify) {
                    pluginFuncs_.urlnotify(&it->second->npp, url.c_str(), NPRES_DONE, notifyData);
                }
            });
        }
        return NPERR_NO_ERROR;
    }

    uint64_t nid = 0;
    if (wantNotify) {
        nid = inst->nextNotifyId++;
        inst->pendingNotifies[nid] = {notifyData, url};
    }
    if (callbacks_.onFetchURL) {
        callbacks_.onFetchURL(inst->instanceId, url, inst->pageURL, target, "GET", {}, wantNotify, nid);
    }
    return NPERR_NO_ERROR;
}

NPError PluginHost::handleNPNPostURL(PluginInstanceWin *inst, const std::string &url, const std::string &target,
                                     const std::vector<uint8_t> &body, bool isFile, void *notifyData, bool wantNotify) {
    if (!inst || inst->destroyed || inst->pendingDestroy) return NPERR_INVALID_INSTANCE_ERROR;
    std::vector<uint8_t> payload = body;
    if (isFile && !body.empty()) {
        std::string path((const char *)body.data(), body.size());
        std::ifstream f(utf8ToWide(path).c_str(), std::ios::binary);
        if (f) payload.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
    }
    uint64_t nid = 0;
    if (wantNotify) {
        nid = inst->nextNotifyId++;
        inst->pendingNotifies[nid] = {notifyData, url};
    }
    if (callbacks_.onFetchURL) {
        callbacks_.onFetchURL(inst->instanceId, url, inst->pageURL, target, "POST", payload, wantNotify, nid);
    }
    return NPERR_NO_ERROR;
}

std::string PluginHost::handleNPNGetCookies(PluginInstanceWin *inst, const std::string &url) {
    if (!inst || !callbacks_.onGetCookies) return "";
    return callbacks_.onGetCookies(inst->instanceId, url);
}

void PluginHost::deliverStreamOpen(const std::string &instanceId, const std::string &streamId,
                                   const std::string &url, const std::string &mimeType,
                                   uint32_t totalLen, const std::string &headers,
                                   bool wantNotify, uint64_t notifyId) {
    postTask([this, instanceId, streamId, url, mimeType, totalLen, headers, wantNotify, notifyId]() {
        auto it = instances_.find(instanceId);
        if (it == instances_.end() || it->second->destroyed || it->second->pendingDestroy) return;
        PluginInstanceWin *inst = it->second;

        auto *st = new ActiveStreamWin();
        st->streamId = streamId;
        st->url = url;
        st->mimeType = mimeType.empty() ? "application/x-shockwave-flash" : mimeType;
        st->headers = headers;
        st->wantNotify = wantNotify;
        st->notifyId = notifyId;
        if (wantNotify && inst->pendingNotifies.count(notifyId)) {
            st->notifyData = inst->pendingNotifies[notifyId].first;
        }
        st->npStream.url = st->url.c_str();
        st->npStream.headers = st->headers.empty() ? nullptr : st->headers.c_str();
        st->npStream.end = totalLen;
        st->npStream.notifyData = st->notifyData;
        st->npStream.ndata = st;

        uint16_t stype = NP_NORMAL;
        NPError err = pluginFuncs_.newstream
            ? pluginFuncs_.newstream(&inst->npp, (char *)st->mimeType.c_str(), &st->npStream, 0, &stype)
            : NPERR_NO_ERROR;
        if (err != NPERR_NO_ERROR) {
            delete st;
            if (wantNotify) deliverURLNotifyOnThread(inst, notifyId, url, NPRES_NETWORK_ERR);
            return;
        }
        st->stype = stype;
        if (stype == NP_ASFILE || stype == NP_ASFILEONLY) {
            wchar_t tmpDir[MAX_PATH]{}, tmpFile[MAX_PATH]{};
            GetTempPathW(MAX_PATH, tmpDir);
            GetTempFileNameW(tmpDir, L"tfb", 0, tmpFile);
            st->tempFilePath = tmpFile;
            st->tempFile = CreateFileW(tmpFile, GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_TEMPORARY, nullptr);
        }
        inst->streams[streamId] = st;
    });
}

void PluginHost::deliverStreamData(const std::string &instanceId, const std::string &streamId, std::vector<uint8_t> chunk) {
    postTask([this, instanceId, streamId, chunk = std::move(chunk)]() {
        auto it = instances_.find(instanceId);
        if (it == instances_.end() || it->second->destroyed || it->second->pendingDestroy) return;
        PluginInstanceWin *inst = it->second;
        auto sit = inst->streams.find(streamId);
        if (sit == inst->streams.end() || sit->second->closed || chunk.empty()) return;
        ActiveStreamWin *st = sit->second;

        if (st->tempFile != INVALID_HANDLE_VALUE) {
            DWORD written = 0;
            WriteFile(st->tempFile, chunk.data(), (DWORD)chunk.size(), &written, nullptr);
        }
        if (st->stype != NP_ASFILEONLY && pluginFuncs_.write) {
            int32_t rem = (int32_t)chunk.size();
            int32_t pos = 0;
            while (rem > 0 && !inst->destroyed && !inst->pendingDestroy && !st->closed) {
                int32_t ready = pluginFuncs_.writeready ? pluginFuncs_.writeready(&inst->npp, &st->npStream) : rem;
                if (ready <= 0) ready = rem;
                int32_t toWrite = std::min(rem, ready);
                setTraceStage("NPP_Write");
                int32_t w = pluginFuncs_.write(&inst->npp, &st->npStream, st->offset, toWrite, (void *)(chunk.data() + pos));
                setTraceStage("idle");
                if (w <= 0) { if (w < 0) st->closed = true; break; }
                st->offset += w;
                pos += w;
                rem -= w;
            }
        } else {
            st->offset += (int32_t)chunk.size();
        }
    });
}

void PluginHost::deliverStreamEnd(const std::string &instanceId, const std::string &streamId, int16_t reason) {
    postTask([this, instanceId, streamId, reason]() {
        auto it = instances_.find(instanceId);
        if (it == instances_.end() || it->second->destroyed || it->second->pendingDestroy) return;
        PluginInstanceWin *inst = it->second;
        auto sit = inst->streams.find(streamId);
        if (sit == inst->streams.end()) return;
        ActiveStreamWin *st = sit->second;

        if (st->tempFile != INVALID_HANDLE_VALUE) {
            CloseHandle(st->tempFile);
            st->tempFile = INVALID_HANDLE_VALUE;
            if (reason == NPRES_DONE && pluginFuncs_.asfile && !st->tempFilePath.empty() && !inst->pendingDestroy) {
                std::string p8 = wideToUtf8(st->tempFilePath);
                pluginFuncs_.asfile(&inst->npp, &st->npStream, p8.c_str());
            }
        }
        if (pluginFuncs_.destroystream && !inst->destroyed) {
            pluginFuncs_.destroystream(&inst->npp, &st->npStream, reason);
        }
        if (st->wantNotify && st->notifyId > 0 && !inst->destroyed && !inst->pendingDestroy) {
            deliverURLNotifyOnThread(inst, st->notifyId, st->url, reason);
        }
        if (!st->tempFilePath.empty()) DeleteFileW(st->tempFilePath.c_str());
        delete st;
        inst->streams.erase(streamId);
    });
}

void PluginHost::deliverURLNotify(const std::string &instanceId, uint64_t notifyId, const std::string &url, int16_t reason) {
    postTask([this, instanceId, notifyId, url, reason]() {
        auto it = instances_.find(instanceId);
        if (it != instances_.end()) deliverURLNotifyOnThread(it->second, notifyId, url, reason);
    });
}

#pragma mark - Timers & Async Calls

uint32_t PluginHost::scheduleTimer(PluginInstanceWin *inst, uint32_t intervalMs, bool repeat, void (*cb)(NPP, uint32_t)) {
    if (!inst || inst->destroyed || inst->pendingDestroy) return 0;
    uint32_t tid = nextTimerId_++;
    timers_[tid] = PluginTimerWin{tid, repeat, cb, inst->instanceId};
    SetTimer(msgHwnd_, (UINT_PTR)tid, std::max<UINT>(1, intervalMs), nullptr);
    return tid;
}

void PluginHost::unscheduleTimer(uint32_t timerId) {
    if (timers_.erase(timerId) > 0 && msgHwnd_) {
        KillTimer(msgHwnd_, (UINT_PTR)timerId);
    }
}

void PluginHost::scheduleAsyncCall(NPP npp, void (*func)(void *), void *userData) {
    if (!func) return;
    auto *inst = instFromNPP(npp);
    if (npp && (!inst || inst->destroyed || inst->pendingDestroy)) return;
    std::string instId = inst ? inst->instanceId : "";
    postTask([this, hasInst = (npp != nullptr), instId, func, userData]() {
        if (!running_.load()) return;
        if (hasInst) {
            auto it = instances_.find(instId);
            if (it == instances_.end() || it->second->destroyed || it->second->pendingDestroy) return;
        }
        func(userData);
    });
}

#pragma mark - NPRuntime & Synchronous Trampoline

bool PluginHost::evaluateJS(PluginInstanceWin *inst, const std::string &script, NPVariant *outResult) {
    if (outResult) VOID_TO_NPVARIANT(*outResult);
    if (!inst || inst->destroyed || inst->pendingDestroy) return false;
    if (std::getenv("MACFLASH_DEBUG")) {
        std::fprintf(stderr, "[NPAPI][EVAL] tramp=%zu script=%.90s\n",
                     activeTrampolineStack_.size(), script.c_str());
    }
    setTraceStage("evaluateJS");

    if (!activeTrampolineStack_.empty() && mainFiber_) {
        // Yield current call fiber directly back to WebView2's ScriptDialogOpening (zero deadlock!)
        uint32_t callId = activeTrampolineStack_.back();
        auto it = sessions_.find(callId);
        if (it == sessions_.end()) return false;
        auto sess = it->second;

        uint32_t evalReqId = nextCallId_.fetch_add(1);
        JsonValue pkt = JsonValue::makeObject();
        pkt.obj["trampolineEval"] = JsonValue::makeString(script);
        pkt.obj["callId"] = JsonValue::makeNumber((double)callId);
        pkt.obj["evalReqId"] = JsonValue::makeNumber((double)evalReqId);

        sess->pendingEvalReqId = evalReqId;
        sess->evalReplyOk = false;
        sess->uiPacketJson = pkt.dump();

        SwitchToFiber(mainFiber_);

        if (!sess->evalReplyOk) return false;
        if (outResult) NPRuntimeWin::decodeVariant(sess->evalReplyVal, outResult);
        return true;
    }

    if (!callbacks_.onEvalJS) return false;

    // Fire-and-forget async eval for void scripts & ExternalInterface bootstrap definitions.
    // Pumping nested Win32 messages during WebView2 ExecuteScript triggers Chromium ScriptDialog reentrancy deadlocks!
    bool isBootstrap = (script.rfind("function __flash__", 0) == 0 ||
                        script.find("__flash__addCallback") != std::string::npos ||
                        script.find("__flash__removeCallback") != std::string::npos);
    if (!outResult || isBootstrap) {
        callbacks_.onEvalJS(inst->instanceId, script, [](bool, const JsonValue &) {});
        setTraceStage("idle");
        return true;
    }

    ScopedNestedPump pump(*this, inst);
    struct EvalState {
        bool done = false;
        bool ok = false;
        JsonValue val;
    };
    auto st = std::make_shared<EvalState>();
    callbacks_.onEvalJS(inst->instanceId, script, [st](bool rOk, const JsonValue &rVal) {
        st->ok = rOk;
        st->val = rVal;
        st->done = true;
    });

    ULONGLONG deadline = GetTickCount64() + 1500;
    while (!st->done && !inst->destroyed && !inst->pendingDestroy) {
        MSG m;
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
            if (m.message == WM_QUIT) {
                PostQuitMessage((int)m.wParam);
                deadline = 0;
                break;
            }
            TranslateMessage(&m);
            DispatchMessageW(&m);
            if (st->done || inst->destroyed || inst->pendingDestroy) break;
        }
        if (st->done || inst->destroyed || inst->pendingDestroy) break;
        ULONGLONG now = GetTickCount64();
        if (now >= deadline) break;
        DWORD rem = (DWORD)std::min<ULONGLONG>(15, deadline - now);
        MsgWaitForMultipleObjects(0, nullptr, FALSE, rem, QS_ALLINPUT);
    }
    if (st->done && st->ok && outResult) NPRuntimeWin::decodeVariant(st->val, outResult);
    if (std::getenv("MACFLASH_DEBUG") && !st->done && !inst->pendingDestroy) {
        std::fprintf(stderr, "[NPAPI][EVAL][TIMEOUT] script=%.90s\n", script.c_str());
    }
    setTraceStage("idle");
    return st->done && st->ok;
}

bool PluginHost::hostGetProperty(PluginInstanceWin *inst, const std::string &expr, const std::string &prop, NPVariant *result) {
    if (expr == "window" || expr == "window.top" || expr == "window.self" || expr == "window.parent") {
        if (prop == "window" || prop == "top" || prop == "self" || prop == "parent") {
            OBJECT_TO_NPVARIANT(NPRuntimeWin::createHostProxy(inst, "window." + prop), *result);
            return true;
        }
        if (prop == "location") { OBJECT_TO_NPVARIANT(NPRuntimeWin::createHostProxy(inst, "window.location"), *result); return true; }
        if (prop == "document") { OBJECT_TO_NPVARIANT(NPRuntimeWin::createHostProxy(inst, "document"), *result); return true; }
        if (prop == "navigator") { OBJECT_TO_NPVARIANT(NPRuntimeWin::createHostProxy(inst, "navigator"), *result); return true; }
    }
    if (expr.size() >= 8 && expr.compare(expr.size() - 8, 8, "location") == 0) {
        std::string v = inst->envSnapshot.getString(prop);
        if (prop == "href" && v.empty()) v = inst->pageURL;
        if (!v.empty()) { NPRuntimeWin::setVariantString(result, v); return true; }
    }
    if (expr == "document") {
        if (prop == "location") { OBJECT_TO_NPVARIANT(NPRuntimeWin::createHostProxy(inst, "document.location"), *result); return true; }
        if (prop == "URL" || prop == "documentURI") { NPRuntimeWin::setVariantString(result, inst->envSnapshot.getString("href", inst->pageURL)); return true; }
        if (prop == "domain") { NPRuntimeWin::setVariantString(result, inst->envSnapshot.getString("hostname")); return true; }
        if (prop == "title") { NPRuntimeWin::setVariantString(result, inst->envSnapshot.getString("title")); return true; }
    }
    if (expr == "navigator" && prop == "userAgent") {
        NPRuntimeWin::setVariantString(result, inst->userAgent);
        return true;
    }
    if (expr.rfind("window.__macflashGetEl(", 0) == 0 && (prop == "id" || prop == "name")) {
        NPRuntimeWin::setVariantString(result, inst->envSnapshot.getString("elementId", inst->instanceId));
        return true;
    }
    std::string script = "(function(){ var o = " + expr + "; return o ? o[" + JsonValue::escapeString(prop) + "] : undefined; })()";
    return evaluateJS(inst, script, result);
}

bool PluginHost::hostSetProperty(PluginInstanceWin *inst, const std::string &expr, const std::string &prop, const NPVariant *val) {
    std::string script = "(function(){ var o = " + expr + "; if(o) o[" + JsonValue::escapeString(prop) +
                         "] = window.__macflashDecode(" + NPRuntimeWin::encodeVariant(val).dump() + "); })()";
    return evaluateJS(inst, script, nullptr);
}

bool PluginHost::hostInvoke(PluginInstanceWin *inst, const std::string &expr, const std::string &method,
                            const NPVariant *args, uint32_t argc, NPVariant *result) {
    if (expr.size() >= 8 && expr.compare(expr.size() - 8, 8, "location") == 0 && method == "toString") {
        NPRuntimeWin::setVariantString(result, inst->envSnapshot.getString("href", inst->pageURL));
        return true;
    }
    JsonValue arr = JsonValue::makeArray();
    for (uint32_t i = 0; i < argc; i++) arr.arr.push_back(NPRuntimeWin::encodeVariant(&args[i]));
    std::string script;
    if (method.empty()) {
        script = "(function(){ var fn = " + expr + "; var a = (" + arr.dump() + ").map(window.__macflashDecode); return fn.apply(null, a); })()";
    } else {
        script = "(function(){ var o = " + expr + "; var a = (" + arr.dump() + ").map(window.__macflashDecode); return o[" +
                 JsonValue::escapeString(method) + "].apply(o, a); })()";
    }
    return evaluateJS(inst, script, result);
}

bool PluginHost::hasFlashMethod(const std::string &instanceId, const std::string &name) {
    if (!running_.load()) return false;
    auto it = instances_.find(instanceId);
    if (it == instances_.end() || it->second->destroyed || it->second->pendingDestroy || !pluginFuncs_.getvalue) return false;
    NPObject *pluginObj = nullptr;
    pluginFuncs_.getvalue(&it->second->npp, NPPVpluginScriptableNPObject, &pluginObj);
    bool has = false;
    if (pluginObj && pluginObj->_class && pluginObj->_class->hasMethod) {
        has = pluginObj->_class->hasMethod(pluginObj, NPRuntimeWin::getStringIdent(name.c_str()));
    }
    if (pluginObj) NPRuntimeWin::releaseObject(pluginObj);
    return has;
}

VOID WINAPI PluginHost::trampolineFiberProc(LPVOID param) {
    auto *sess = static_cast<TrampolineSession *>(param);
    PluginHost *self = sess->host;

    JsonValue reply = JsonValue::makeObject();
    reply.obj["done"] = JsonValue::makeBool(true);
    reply.obj["ok"] = JsonValue::makeBool(false);
    reply.obj["result"] = JsonValue::makeObject();
    reply.obj["result"].obj["t"] = JsonValue::makeString("void");

    auto it = self->instances_.find(sess->instanceId);
    if (it != self->instances_.end() && !it->second->destroyed && !it->second->pendingDestroy && self->pluginFuncs_.getvalue) {
        NPObject *pluginObj = nullptr;
        self->pluginFuncs_.getvalue(&it->second->npp, NPPVpluginScriptableNPObject, &pluginObj);
        if (pluginObj && pluginObj->_class && pluginObj->_class->invoke) {
            uint32_t argc = (sess->argsArr.type == JsonValue::Array) ? (uint32_t)sess->argsArr.arr.size() : 0;
            std::vector<NPVariant> npArgs(argc);
            for (uint32_t i = 0; i < argc; i++) NPRuntimeWin::decodeVariant(sess->argsArr.arr[i], &npArgs[i]);

            NPVariant ret{};
            VOID_TO_NPVARIANT(ret);
            bool ok = pluginObj->_class->invoke(pluginObj, NPRuntimeWin::getStringIdent(sess->method.c_str()),
                                                argc ? npArgs.data() : nullptr, argc, &ret);

            reply.obj["ok"] = JsonValue::makeBool(ok);
            reply.obj["result"] = NPRuntimeWin::encodeVariant(&ret);
            NPRuntimeWin::releaseVariantValue(&ret);
            for (auto &a : npArgs) NPRuntimeWin::releaseVariantValue(&a);
        }
        if (pluginObj) NPRuntimeWin::releaseObject(pluginObj);
    }

    sess->uiPacketJson = reply.dump();
    sess->finished = true;
    SwitchToFiber(self->mainFiber_);
}

std::string PluginHost::beginFlashInvoke(const std::string &instanceId, const std::string &method, const JsonValue &argsArr) {
    if (!running_.load() || !mainFiber_) return "{\"ok\":false}";
    auto iit = instances_.find(instanceId);
    if (iit == instances_.end() || iit->second->destroyed || iit->second->pendingDestroy) return "{\"ok\":false}";
    uint32_t callId = nextCallId_.fetch_add(1);
    auto sess = std::make_shared<TrampolineSession>();
    sess->callId = callId;
    sess->host = this;
    sess->instanceId = instanceId;
    sess->method = method;
    sess->argsArr = argsArr;
    sess->callFiber = CreateFiber(0, &PluginHost::trampolineFiberProc, sess.get());
    if (!sess->callFiber) return "{\"ok\":false,\"error\":\"fiber\"}";
    sessions_[callId] = sess;

    activeTrampolineStack_.push_back(callId);
    SwitchToFiber(sess->callFiber);
    activeTrampolineStack_.pop_back();

    std::string packet = sess->uiPacketJson;
    if (sess->finished) {
        DeleteFiber(sess->callFiber);
        sess->callFiber = nullptr;
        sessions_.erase(callId);
    }
    scheduleDeferredDrainIfReady();
    return packet;
}

std::string PluginHost::continueTrampoline(uint32_t callId, uint32_t evalReqId, bool evalOk, const JsonValue &evalResult) {
    auto it = sessions_.find(callId);
    if (it == sessions_.end() || !it->second->callFiber) return "{\"ok\":false}";
    auto sess = it->second;

    if (sess->pendingEvalReqId == evalReqId) {
        sess->evalReplyOk = evalOk;
        sess->evalReplyVal = evalResult;
    }

    activeTrampolineStack_.push_back(callId);
    SwitchToFiber(sess->callFiber);
    activeTrampolineStack_.pop_back();

    std::string packet = sess->uiPacketJson;
    if (sess->finished) {
        DeleteFiber(sess->callFiber);
        sess->callFiber = nullptr;
        sessions_.erase(callId);
    }
    scheduleDeferredDrainIfReady();
    return packet;
}

} // namespace tfb
