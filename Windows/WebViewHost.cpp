#include "WebViewHost.h"
#include "SimpleJson.h"
#include <shlwapi.h>
#include <winhttp.h>
#include <cstdio>
#include <cstdlib>
#include <chrono>
#include <cwctype>
#include <atomic>
#include <fstream>
#include <sstream>

namespace tfb {

static constexpr UINT WM_TFB_UI_TASK = WM_APP + 201;

// Zero-dependency COM event/completion handler template (replaces WIL/WRL)
template <typename Interface, typename Arg1, typename Arg2, typename Fn>
class ComCallback2 : public Interface {
    std::atomic<ULONG> ref_{1};
    Fn fn_;
public:
    explicit ComCallback2(Fn fn) : fn_(std::move(fn)) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown || riid == __uuidof(Interface)) {
            *ppv = static_cast<Interface *>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++ref_; }
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG r = --ref_;
        if (r == 0) delete this;
        return r;
    }
    HRESULT STDMETHODCALLTYPE Invoke(Arg1 a1, Arg2 a2) override {
        return fn_(a1, a2);
    }
};

template <typename Interface, typename Arg1, typename Arg2, typename Fn>
Interface *makeComCb(Fn fn) {
    return new ComCallback2<Interface, Arg1, Arg2, Fn>(std::move(fn));
}

static std::string readFileUtf8(const std::wstring &path) {
    std::ifstream ifs(path.c_str(), std::ios::binary);
    if (!ifs) return "";
    return std::string((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
}

WebViewHost::WebViewHost(HWND mainHwnd, HWND webHostHwnd, PluginHost &pluginHost, NetworkProxy &netProxy)
    : mainHwnd_(mainHwnd), webHostHwnd_(webHostHwnd), uiThreadId_(GetCurrentThreadId()),
      pluginHost_(pluginHost), netProxy_(netProxy) {}

WebViewHost::~WebViewHost() {
    clearAllInstances();
    if (cookieMgr_) { cookieMgr_->Release(); cookieMgr_ = nullptr; }
    if (webview_) { webview_->Release(); webview_ = nullptr; }
    if (controller_) { controller_->Close(); controller_->Release(); controller_ = nullptr; }
    if (env_) { env_->Release(); env_ = nullptr; }
}

void WebViewHost::postToUI(std::function<void()> fn) {
    {
        std::lock_guard<std::mutex> lk(uiTaskMu_);
        uiTasks_.push_back(std::move(fn));
    }
    if (mainHwnd_) PostMessageW(mainHwnd_, WM_TFB_UI_TASK, 0, 0);
}

void WebViewHost::handleMainWindowMessage(UINT msg) {
    if (msg != WM_TFB_UI_TASK) return;
    while (true) {
        std::vector<std::function<void()>> batch;
        {
            std::lock_guard<std::mutex> lk(uiTaskMu_);
            if (uiTasks_.empty()) break;
            batch.swap(uiTasks_);
        }
        for (auto &fn : batch) fn();
    }
}

bool WebViewHost::initialize(const std::wstring &shimJsPath,
                             std::function<void(const std::wstring &)> onUrlChanged,
                             std::function<void()> onReady) {
    std::string rawShim = readFileUtf8(shimJsPath);
    if (rawShim.empty()) {
        std::fprintf(stderr, "[WebView2][ERROR] Failed to read flash_shim.js at: %s\n", wideToUtf8(shimJsPath).c_str());
    } else {
        std::fprintf(stderr, "[WebView2] Loaded flash_shim.js (%zu bytes)\n", rawShim.size());
    }
    shimJs_ = utf8ToWide(rawShim);
    onUrlChanged_ = std::move(onUrlChanged);
    onReady_ = std::move(onReady);

    wchar_t appData[MAX_PATH]{};
    GetTempPathW(MAX_PATH, appData);
    std::wstring userDataFolder = std::wstring(appData) + L"TinyFlashBrowser_WV2";

    auto *envCb = makeComCb<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler, HRESULT, ICoreWebView2Environment *>(
        [this](HRESULT hr, ICoreWebView2Environment *env) -> HRESULT {
            if (FAILED(hr) || !env) {
                std::fprintf(stderr, "[WebView2][ERROR] CreateCoreWebView2Environment failed: hr=0x%08lX\n", (unsigned long)hr);
                return hr;
            }
            env_ = env;
            env_->AddRef();

            auto *ctrlCb = makeComCb<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler, HRESULT, ICoreWebView2Controller *>(
                [this](HRESULT hr2, ICoreWebView2Controller *ctrl) -> HRESULT {
                    if (FAILED(hr2) || !ctrl) {
                        std::fprintf(stderr, "[WebView2][ERROR] CreateCoreWebView2Controller failed: hr=0x%08lX\n", (unsigned long)hr2);
                        return hr2;
                    }
                    std::fprintf(stderr, "[WebView2] Controller ready!\n");
                    controller_ = ctrl;
                    controller_->AddRef();
                    controller_->get_CoreWebView2(&webview_);
                    resize();

                    ICoreWebView2Settings *settings = nullptr;
                    if (SUCCEEDED(webview_->get_Settings(&settings)) && settings) {
                        settings->put_AreDefaultScriptDialogsEnabled(FALSE);
                        settings->put_IsWebMessageEnabled(TRUE);
                        settings->put_IsScriptEnabled(TRUE);
                        ICoreWebView2Settings2 *s2 = nullptr;
                        if (SUCCEEDED(settings->QueryInterface(IID_PPV_ARGS(&s2))) && s2) {
                            s2->put_UserAgent(L"Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/120.0.0.0 Safari/537.36");
                            s2->Release();
                        }
                        settings->Release();
                    }

                    ICoreWebView2_2 *wv2 = nullptr;
                    if (SUCCEEDED(webview_->QueryInterface(IID_PPV_ARGS(&wv2))) && wv2) {
                        wv2->get_CookieManager(&cookieMgr_);
                        wv2->Release();
                    }

                    if (!shimJs_.empty()) {
                        webview_->AddScriptToExecuteOnDocumentCreated(shimJs_.c_str(), nullptr);
                    }

                    EventRegistrationToken tok{};
                    webview_->add_WebMessageReceived(
                        makeComCb<ICoreWebView2WebMessageReceivedEventHandler, ICoreWebView2 *, ICoreWebView2WebMessageReceivedEventArgs *>(
                            [this](ICoreWebView2 *, ICoreWebView2WebMessageReceivedEventArgs *args) -> HRESULT {
                                LPWSTR raw = nullptr;
                                if (SUCCEEDED(args->get_WebMessageAsJson(&raw)) && raw) {
                                    handleWebMessage(raw, nullptr);
                                    CoTaskMemFree(raw);
                                }
                                return S_OK;
                            }), &tok);

                    webview_->add_ScriptDialogOpening(
                        makeComCb<ICoreWebView2ScriptDialogOpeningEventHandler, ICoreWebView2 *, ICoreWebView2ScriptDialogOpeningEventArgs *>(
                            [this](ICoreWebView2 *, ICoreWebView2ScriptDialogOpeningEventArgs *args) -> HRESULT {
                                handleDialogOpening(args);
                                return S_OK;
                            }), &tok);

                    webview_->add_NavigationStarting(
                        makeComCb<ICoreWebView2NavigationStartingEventHandler, ICoreWebView2 *, ICoreWebView2NavigationStartingEventArgs *>(
                            [this](ICoreWebView2 *, ICoreWebView2NavigationStartingEventArgs *args) -> HRESULT {
                                clearAllInstances();
                                LPWSTR uri = nullptr;
                                if (SUCCEEDED(args->get_Uri(&uri)) && uri) {
                                    if (onUrlChanged_) onUrlChanged_(uri);
                                    CoTaskMemFree(uri);
                                }
                                return S_OK;
                            }), &tok);

                    webview_->add_NewWindowRequested(
                        makeComCb<ICoreWebView2NewWindowRequestedEventHandler, ICoreWebView2 *, ICoreWebView2NewWindowRequestedEventArgs *>(
                            [this](ICoreWebView2 *, ICoreWebView2NewWindowRequestedEventArgs *args) -> HRESULT {
                                handleNewWindow(args);
                                return S_OK;
                            }), &tok);

                    // Subscribe to all child iframes so cross-origin & same-origin iframe SWFs work seamlessly
                    ICoreWebView2_4 *wv4 = nullptr;
                    if (SUCCEEDED(webview_->QueryInterface(IID_PPV_ARGS(&wv4))) && wv4) {
                        wv4->add_FrameCreated(
                            makeComCb<ICoreWebView2FrameCreatedEventHandler, ICoreWebView2 *, ICoreWebView2FrameCreatedEventArgs *>(
                                [this](ICoreWebView2 *, ICoreWebView2FrameCreatedEventArgs *args) -> HRESULT {
                                    ICoreWebView2Frame *frame = nullptr;
                                    if (SUCCEEDED(args->get_Frame(&frame)) && frame) {
                                        attachSubFrame(frame);
                                        frame->Release();
                                    }
                                    return S_OK;
                                }), &tok);
                        wv4->Release();
                    }

                    if (!pendingUrl_.empty()) {
                        std::wstring u = pendingUrl_;
                        pendingUrl_.clear();
                        navigate(u);
                    }
                    if (onReady_) onReady_();
                    return S_OK;
                });
            env_->CreateCoreWebView2Controller(webHostHwnd_, ctrlCb);
            ctrlCb->Release();
            return S_OK;
        });

    HRESULT hr = CreateCoreWebView2EnvironmentWithOptions(nullptr, userDataFolder.c_str(), nullptr, envCb);
    envCb->Release();
    if (FAILED(hr)) {
        std::fprintf(stderr, "[WebView2][ERROR] CreateCoreWebView2EnvironmentWithOptions returned hr=0x%08lX\n", (unsigned long)hr);
    }
    return SUCCEEDED(hr);
}

void WebViewHost::attachSubFrame(ICoreWebView2Frame *frame) {
    ICoreWebView2Frame2 *f2 = nullptr;
    if (FAILED(frame->QueryInterface(IID_PPV_ARGS(&f2))) || !f2) return;
    f2->AddRef(); // Keep alive until FrameDestroyed
    EventRegistrationToken tok{};
    f2->add_WebMessageReceived(
        makeComCb<ICoreWebView2FrameWebMessageReceivedEventHandler, ICoreWebView2Frame *, ICoreWebView2WebMessageReceivedEventArgs *>(
            [this, f2](ICoreWebView2Frame *, ICoreWebView2WebMessageReceivedEventArgs *args) -> HRESULT {
                LPWSTR raw = nullptr;
                if (SUCCEEDED(args->get_WebMessageAsJson(&raw)) && raw) {
                    handleWebMessage(raw, f2);
                    CoTaskMemFree(raw);
                }
                return S_OK;
            }), &tok);

    frame->add_Destroyed(
        makeComCb<ICoreWebView2FrameDestroyedEventHandler, ICoreWebView2Frame *, IUnknown *>(
            [this, f2](ICoreWebView2Frame *, IUnknown *) -> HRESULT {
                for (auto it = instances_.begin(); it != instances_.end(); ) {
                    if (it->second.frame == f2) {
                        pluginHost_.destroyInstance(it->first);
                        it = instances_.erase(it);
                    } else {
                        ++it;
                    }
                }
                f2->Release();
                return S_OK;
            }), &tok);
    f2->Release();
}

void WebViewHost::resize() {
    if (!controller_ || !webHostHwnd_) return;
    RECT rc{};
    GetClientRect(webHostHwnd_, &rc);
    controller_->put_Bounds(rc);
    pluginHost_.syncAllWindowPositions();
}

void WebViewHost::navigate(const std::wstring &urlOrPath) {
    if (urlOrPath.empty()) return;
    if (GetCurrentThreadId() != uiThreadId_) {
        postToUI([this, urlOrPath]() { navigate(urlOrPath); });
        return;
    }
    if (!webview_) { pendingUrl_ = urlOrPath; return; }

    DWORD attr = GetFileAttributesW(urlOrPath.c_str());
    if (attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY)) {
        std::wstring lower = urlOrPath;
        for (auto &c : lower) c = towlower(c);
        if (lower.size() > 4 && lower.compare(lower.size() - 4, 4, L".swf") == 0) {
            loadLocalSwf(urlOrPath);
            return;
        }
        wchar_t urlBuf[4096]{};
        DWORD len = 4096;
        if (SUCCEEDED(UrlCreateFromPathW(urlOrPath.c_str(), urlBuf, &len, 0))) {
            webview_->Navigate(urlBuf);
            return;
        }
    }

    std::wstring target = urlOrPath;
    if (target.find(L"://") == std::wstring::npos) {
        target = L"https://" + target;
    }
    webview_->Navigate(target.c_str());
}

void WebViewHost::loadLocalSwf(const std::wstring &swfPath) {
    if (!webview_) { pendingUrl_ = swfPath; return; }
    wchar_t urlBuf[4096]{};
    DWORD len = 4096;
    std::wstring swfUrl = swfPath;
    if (SUCCEEDED(UrlCreateFromPathW(swfPath.c_str(), urlBuf, &len, 0))) swfUrl = urlBuf;

    wchar_t tmpDir[MAX_PATH]{};
    GetTempPathW(MAX_PATH, tmpDir);
    std::wstring wrapPath = std::wstring(tmpDir) + L"tinyflash_standalone.html";
    std::ofstream ofs(wrapPath.c_str(), std::ios::binary);
    ofs << "<!doctype html><html><head><meta charset='utf-8'>"
        << "<style>html,body{margin:0;padding:0;width:100%;height:100%;background:#14192e;overflow:hidden;}"
        << "embed{width:100vw;height:100vh;display:block;}</style></head><body>"
        << "<embed id='standalone_swf' src='" << wideToUtf8(swfUrl)
        << "' type='application/x-shockwave-flash' allowscriptaccess='always' wmode='window'></embed></body></html>";
    ofs.close();

    DWORD ulen = 4096;
    if (SUCCEEDED(UrlCreateFromPathW(wrapPath.c_str(), urlBuf, &ulen, 0))) {
        webview_->Navigate(urlBuf);
    }
    if (onUrlChanged_) onUrlChanged_(swfPath);
}

void WebViewHost::goBack()    { if (webview_) webview_->GoBack(); }
void WebViewHost::goForward() { if (webview_) webview_->GoForward(); }
void WebViewHost::reload()    { if (webview_) webview_->Reload(); }

void WebViewHost::clearAllInstances() {
    for (auto &kv : instances_) {
        pluginHost_.destroyInstance(kv.first);
    }
    instances_.clear();
}

static FlashGeom parseGeom(const JsonValue *g) {
    FlashGeom r;
    if (!g || g->type != JsonValue::Object) return r;
    r.x = g->getNumber("x");
    r.y = g->getNumber("y");
    r.width = g->getNumber("width", 300);
    r.height = g->getNumber("height", 200);
    r.visX = g->get("visX") ? g->getNumber("visX") : r.x;
    r.visY = g->get("visY") ? g->getNumber("visY") : r.y;
    r.visWidth = g->get("visWidth") ? g->getNumber("visWidth") : r.width;
    r.visHeight = g->get("visHeight") ? g->getNumber("visHeight") : r.height;
    r.visible = g->getBool("visible", true);
    r.dpr = g->getNumber("dpr", 1.0);
    return r;
}

void WebViewHost::handleWebMessage(const std::wstring &jsonMsg, ICoreWebView2Frame2 *sourceFrame) {
    JsonValue body;
    if (!parseJson(wideToUtf8(jsonMsg), body) || body.type != JsonValue::Object) return;
    std::string cmd = body.getString("cmd");
    std::string instId = body.getString("instanceId");
    if (cmd.empty() || instId.empty()) return;

    if (std::getenv("MACFLASH_DEBUG")) {
        if (cmd == "hb") {
            std::fprintf(stderr, "[JS-HB] %s\n", body.getString("info").c_str());
            return;
        }
        const JsonValue *g = body.get("geom");
        if (g && g->type == JsonValue::Object && !g->getString("dbg").empty()) {
            std::fprintf(stderr, "[GEOM-DBG] %s %s %s\n", cmd.c_str(), instId.c_str(), g->getString("dbg").c_str());
        }
    }
    if (cmd == "hb") return;

    if (cmd == "create") {
        std::map<std::string, std::string> params;
        if (auto *p = body.get("params"); p && p->type == JsonValue::Object) {
            for (const auto &kv : p->obj) {
                if (kv.second.type == JsonValue::String) params[kv.first] = kv.second.str;
            }
        }
        std::string srcURL = body.getString("srcURL");
        std::string pageURL = body.getString("pageURL");
        JsonValue env = body.get("env") ? *body.get("env") : JsonValue::makeObject();
        FlashGeom geom = parseGeom(body.get("geom"));

        instances_[instId] = InstEntry{instId, srcURL, pageURL, sourceFrame};
        std::fprintf(stderr, "[WebView2] Create Flash instance %s src=%s rect=(%.0f,%.0f %.0fx%.0f)\n",
                     instId.c_str(), srcURL.c_str(), geom.x, geom.y, geom.width, geom.height);
        pluginHost_.createInstance(instId, params, pageURL, env, geom, [this, instId, srcURL, pageURL](bool ok) {
            if (!ok) {
                std::fprintf(stderr, "[WebView2][ERROR] PluginHost::createInstance failed for %s\n", instId.c_str());
            } else if (!srcURL.empty()) {
                netProxy_.fetchURL(instId, srcURL, pageURL, "GET", {}, false, 0);
            }
        });
    } else if (cmd == "geometry") {
        pluginHost_.updateGeometry(instId, parseGeom(body.get("geom")));
    } else if (cmd == "destroy") {
        instances_.erase(instId);
        pluginHost_.destroyInstance(instId);
    }
}

void WebViewHost::handleDialogOpening(ICoreWebView2ScriptDialogOpeningEventArgs *args) {
    PluginHost::setTraceStage("ScriptDialogOpening");
    COREWEBVIEW2_SCRIPT_DIALOG_KIND kind{};
    args->get_Kind(&kind);
    LPWSTR msgW = nullptr;
    args->get_Message(&msgW);
    std::string msg = msgW ? wideToUtf8(msgW) : "";
    if (msgW) CoTaskMemFree(msgW);
    if (std::getenv("MACFLASH_DEBUG")) {
        std::fprintf(stderr, "[WebView2][DIALOG] kind=%d msg=%.100s\n", (int)kind, msg.c_str());
    }

    if (kind == COREWEBVIEW2_SCRIPT_DIALOG_KIND_PROMPT) {
        static const std::string kHas = "__macflash_has__:";
        static const std::string kRpc = "__macflash_rpc__:";
        static const std::string kTramp = "__macflash_rpc_trampoline__:";

        if (msg.rfind(kHas, 0) == 0) {
            JsonValue req;
            bool has = false;
            if (parseJson(msg.substr(kHas.size()), req)) {
                has = pluginHost_.hasFlashMethod(req.getString("instanceId"), req.getString("name"));
            }
            args->put_ResultText(has ? L"1" : L"0");
            args->Accept();
            PluginHost::setTraceStage("idle");
            return;
        }
        if (msg.rfind(kRpc, 0) == 0) {
            JsonValue req;
            std::string reply = "{\"ok\":false}";
            if (parseJson(msg.substr(kRpc.size()), req)) {
                JsonValue emptyArr = JsonValue::makeArray();
                const JsonValue &a = req.get("args") ? *req.get("args") : emptyArr;
                reply = pluginHost_.beginFlashInvoke(req.getString("instanceId"), req.getString("method"), a);
            }
            args->put_ResultText(utf8ToWide(reply).c_str());
            args->Accept();
            PluginHost::setTraceStage("idle");
            return;
        }
        if (msg.rfind(kTramp, 0) == 0) {
            JsonValue rep;
            std::string reply = "{\"ok\":false}";
            if (parseJson(msg.substr(kTramp.size()), rep)) {
                JsonValue voidVal = JsonValue::makeObject();
                voidVal.obj["t"] = JsonValue::makeString("void");
                const JsonValue &rv = rep.get("result") ? *rep.get("result") : voidVal;
                reply = pluginHost_.continueTrampoline(
                    (uint32_t)rep.getNumber("callId"),
                    (uint32_t)rep.getNumber("evalReqId"),
                    rep.getBool("ok"),
                    rv);
            }
            args->put_ResultText(utf8ToWide(reply).c_str());
            args->Accept();
            PluginHost::setTraceStage("idle");
            return;
        }
    }

    // Never block on a native modal MessageBox (it disables mainHwnd behind Flash overlay!)
    std::fprintf(stderr, "[WebView2][DIALOG-IGNORED] kind=%d msg=%.120s\n", (int)kind, msg.c_str());
    args->Accept();
    PluginHost::setTraceStage("idle");
}

void WebViewHost::handleNewWindow(ICoreWebView2NewWindowRequestedEventArgs *args) {
    // Open popup window sharing the same WebView2 environment & cookies (for OAuth / 4399 / QQ logins)
    if (!env_) return;
    ICoreWebView2Deferral *deferral = nullptr;
    args->GetDeferral(&deferral);
    args->put_Handled(TRUE);

    LPWSTR uriW = nullptr;
    args->get_Uri(&uriW);
    std::wstring title = (uriW && *uriW) ? std::wstring(uriW) : L"Popup";
    if (uriW) CoTaskMemFree(uriW);

    HWND popup = CreateWindowExW(0, L"TinyFlashPopupWindow", title.c_str(),
                                 WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                                 CW_USEDEFAULT, CW_USEDEFAULT, 640, 520,
                                 nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);

    args->AddRef();
    auto *cb = makeComCb<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler, HRESULT, ICoreWebView2Controller *>(
        [popup, args, deferral](HRESULT hr, ICoreWebView2Controller *ctrl) -> HRESULT {
            if (SUCCEEDED(hr) && ctrl) {
                ctrl->AddRef();
                RECT rc{};
                GetClientRect(popup, &rc);
                ctrl->put_Bounds(rc);
                SetWindowLongPtrW(popup, GWLP_USERDATA, (LONG_PTR)ctrl);

                ICoreWebView2 *pwv = nullptr;
                if (SUCCEEDED(ctrl->get_CoreWebView2(&pwv)) && pwv) {
                    args->put_NewWindow(pwv);
                    EventRegistrationToken tok{};
                    pwv->add_WindowCloseRequested(
                        makeComCb<ICoreWebView2WindowCloseRequestedEventHandler, ICoreWebView2 *, IUnknown *>(
                            [popup](ICoreWebView2 *, IUnknown *) -> HRESULT {
                                DestroyWindow(popup);
                                return S_OK;
                            }), &tok);
                    pwv->Release();
                }
            }
            args->Release();
            if (deferral) { deferral->Complete(); deferral->Release(); }
            return S_OK;
        });
    env_->CreateCoreWebView2Controller(popup, cb);
    cb->Release();
}

void WebViewHost::evalJSAsync(const std::string &instanceId, const std::string &script,
                              std::function<void(bool, const JsonValue &)> done) {
    auto runOnUI = [this, instanceId, script, done]() {
        if (!webview_) {
            done(false, JsonValue::makeObject());
            return;
        }
        std::wstring wrapped = utf8ToWide("window.__macflashEvalWrapped(" + JsonValue::escapeString(script) + ")");
        auto *cb = makeComCb<ICoreWebView2ExecuteScriptCompletedHandler, HRESULT, LPCWSTR>(
            [done](HRESULT hr, LPCWSTR jsonOut) -> HRESULT {
                if (FAILED(hr) || !jsonOut) {
                    done(false, JsonValue::makeObject());
                    return S_OK;
                }
                // WebView2 ExecuteScript returns a JSON-encoded string literal when JS returns a string
                JsonValue outer;
                if (parseJson(wideToUtf8(jsonOut), outer) && outer.type == JsonValue::String) {
                    JsonValue inner;
                    if (parseJson(outer.str, inner) && inner.type == JsonValue::Object) {
                        done(inner.getBool("ok"), inner.get("result") ? *inner.get("result") : JsonValue::makeObject());
                        return S_OK;
                    }
                }
                done(false, JsonValue::makeObject());
                return S_OK;
            });

        ICoreWebView2Frame2 *targetFrame = nullptr;
        auto it = instances_.find(instanceId);
        if (it != instances_.end()) targetFrame = it->second.frame;

        if (targetFrame) {
            targetFrame->ExecuteScript(wrapped.c_str(), cb);
        } else {
            webview_->ExecuteScript(wrapped.c_str(), cb);
        }
        cb->Release();
    };

    if (GetCurrentThreadId() == uiThreadId_) runOnUI();
    else postToUI(std::move(runOnUI));
}

static std::string extractHostKey(const std::string &url) {
    auto p = url.find("://");
    if (p == std::string::npos) return url;
    auto s = url.find('/', p + 3);
    return (s == std::string::npos) ? url.substr(p + 3) : url.substr(p + 3, s - p - 3);
}

std::string WebViewHost::getCookiesSync(const std::string &url) {
    if (!cookieMgr_) return "";
    std::string hostKey = extractHostKey(url);
    ULONGLONG now = GetTickCount64();
    {
        std::lock_guard<std::mutex> lk(cookieCacheMu_);
        auto it = cookieCache_.find(hostKey);
        if (it != cookieCache_.end() && (now - it->second.tsMs) < 2000) {
            return it->second.value;
        }
    }

    struct CookieReq {
        std::mutex mu;
        std::condition_variable cv;
        bool done = false;
        std::string out;
    };
    auto req = std::make_shared<CookieReq>();

    auto startQuery = [this, url, hostKey, req]() {
        if (!cookieMgr_) {
            std::lock_guard<std::mutex> lk(req->mu);
            req->done = true;
            req->cv.notify_all();
            return;
        }
        auto *cb = makeComCb<ICoreWebView2GetCookiesCompletedHandler, HRESULT, ICoreWebView2CookieList *>(
            [this, hostKey, req](HRESULT hr, ICoreWebView2CookieList *list) -> HRESULT {
                std::string res;
                if (SUCCEEDED(hr) && list) {
                    UINT count = 0;
                    list->get_Count(&count);
                    for (UINT i = 0; i < count; i++) {
                        ICoreWebView2Cookie *c = nullptr;
                        if (SUCCEEDED(list->GetValueAtIndex(i, &c)) && c) {
                            LPWSTR n = nullptr, v = nullptr;
                            c->get_Name(&n);
                            c->get_Value(&v);
                            if (n && v) {
                                if (!res.empty()) res += "; ";
                                res += wideToUtf8(n) + "=" + wideToUtf8(v);
                            }
                            if (n) CoTaskMemFree(n);
                            if (v) CoTaskMemFree(v);
                            c->Release();
                        }
                    }
                }
                {
                    std::lock_guard<std::mutex> lk(cookieCacheMu_);
                    cookieCache_[hostKey] = {res, GetTickCount64()};
                }
                {
                    std::lock_guard<std::mutex> lk(req->mu);
                    req->out = std::move(res);
                    req->done = true;
                    req->cv.notify_all();
                }
                return S_OK;
            });
        cookieMgr_->GetCookies(utf8ToWide(url).c_str(), cb);
        cb->Release();
    };

    if (GetCurrentThreadId() == uiThreadId_) {
        PluginHost::ScopedNestedPump pump(pluginHost_);
        startQuery();
        ULONGLONG deadline = GetTickCount64() + 300;
        while (true) {
            {
                std::lock_guard<std::mutex> lk(req->mu);
                if (req->done) return req->out;
            }
            MSG m;
            while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
                if (m.message == WM_QUIT) {
                    PostQuitMessage((int)m.wParam);
                    deadline = 0;
                    break;
                }
                TranslateMessage(&m);
                DispatchMessageW(&m);
            }
            if (GetTickCount64() >= deadline) break;
            MsgWaitForMultipleObjects(0, nullptr, FALSE, 10, QS_ALLINPUT);
        }
        std::lock_guard<std::mutex> lk(req->mu);
        return req->out;
    }

    postToUI(std::move(startQuery));
    std::unique_lock<std::mutex> lk(req->mu);
    req->cv.wait_for(lk, std::chrono::milliseconds(400), [&]() { return req->done; });
    return req->out;
}

void WebViewHost::setCookieFromHeaderAsync(const std::string &url, const std::string &setCookieHeader) {
    if (!cookieMgr_ || setCookieHeader.empty()) return;
    {
        std::lock_guard<std::mutex> lk(cookieCacheMu_);
        cookieCache_.erase(extractHostKey(url));
    }
    postToUI([this, url, setCookieHeader]() {
        if (!cookieMgr_) return;
        // Parse "name=value; Domain=...; Path=..."
        auto eq = setCookieHeader.find('=');
        if (eq == std::string::npos || eq == 0) return;
        std::string name = setCookieHeader.substr(0, eq);
        auto semi = setCookieHeader.find(';', eq + 1);
        std::string value = (semi == std::string::npos) ? setCookieHeader.substr(eq + 1)
                                                        : setCookieHeader.substr(eq + 1, semi - eq - 1);

        std::string domain;
        std::string path = "/";
        if (semi != std::string::npos) {
            std::istringstream iss(setCookieHeader.substr(semi + 1));
            std::string attr;
            while (std::getline(iss, attr, ';')) {
                while (!attr.empty() && attr.front() == ' ') attr.erase(attr.begin());
                auto aeq = attr.find('=');
                if (aeq == std::string::npos) continue;
                std::string k = attr.substr(0, aeq);
                std::string v = attr.substr(aeq + 1);
                for (char &ch : k) ch = (char)tolower((unsigned char)ch);
                if (k == "domain") domain = v;
                else if (k == "path") path = v;
            }
        }
        if (domain.empty()) {
            URL_COMPONENTSW uc{};
            uc.dwStructSize = sizeof(uc);
            wchar_t hostBuf[512]{};
            uc.lpszHostName = hostBuf; uc.dwHostNameLength = 512;
            std::wstring wu = utf8ToWide(url);
            if (WinHttpCrackUrl(wu.c_str(), (DWORD)wu.size(), 0, &uc)) domain = wideToUtf8(hostBuf);
        }
        if (domain.empty()) return;

        ICoreWebView2Cookie *cookie = nullptr;
        if (SUCCEEDED(cookieMgr_->CreateCookie(utf8ToWide(name).c_str(), utf8ToWide(value).c_str(),
                                               utf8ToWide(domain).c_str(), utf8ToWide(path).c_str(), &cookie)) && cookie) {
            cookieMgr_->AddOrUpdateCookie(cookie);
            cookie->Release();
        }
    });
}

} // namespace tfb
