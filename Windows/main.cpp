#include <windows.h>
#include <commdlg.h>
#include <shellapi.h>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <memory>
#include "PluginHost.h"
#include "NetworkProxy.h"
#include "WebViewHost.h"
#include "SimpleJson.h"

using namespace tfb;

enum : int {
    ID_BTN_BACK   = 1001,
    ID_BTN_FWD    = 1002,
    ID_BTN_RELOAD = 1003,
    ID_EDIT_URL   = 1004,
    ID_BTN_TOGGLE = 1005,
    ID_BTN_OPEN   = 1006,
    ID_STATUS     = 1007,
};

struct AppState {
    HWND mainHwnd = nullptr;
    HWND btnBack = nullptr, btnFwd = nullptr, btnReload = nullptr;
    HWND urlEdit = nullptr, btnToggle = nullptr, btnOpen = nullptr;
    HWND webHost = nullptr, statusLbl = nullptr;
    WNDPROC origEditProc = nullptr;

    std::unique_ptr<NetworkProxy> netProxy;
    std::unique_ptr<WebViewHost> webView;
    std::wstring pluginName;
};

static AppState gApp;

static std::wstring findShimJsPath() {
    wchar_t exePath[MAX_PATH]{};
    GetModuleFileNameW(nullptr, exePath, MAX_PATH);
    std::wstring dir = exePath;
    auto sl = dir.find_last_of(L"\\/");
    if (sl != std::wstring::npos) dir = dir.substr(0, sl);

    std::wstring candidates[] = {
        dir + L"\\flash_shim.js",
        dir + L"\\..\\HostApp\\Resources\\flash_shim.js",
        L"HostApp\\Resources\\flash_shim.js"
    };
    for (const auto &c : candidates) {
        if (GetFileAttributesW(c.c_str()) != INVALID_FILE_ATTRIBUTES) return c;
    }
    return L"flash_shim.js";
}

static void layoutChildren() {
    if (!gApp.mainHwnd) return;
    RECT rc{};
    GetClientRect(gApp.mainHwnd, &rc);
    int w = rc.right - rc.left;
    int h = rc.bottom - rc.top;
    UINT dpi = GetDpiForWindow(gApp.mainHwnd);
    auto sc = [dpi](int v) { return MulDiv(v, (int)dpi, 96); };

    int tbH = sc(38);
    int stH = sc(24);
    int pad = sc(6);
    int btnW = sc(30);
    int btnH = sc(26);
    int togW = sc(88);
    int openW = sc(112);

    MoveWindow(gApp.btnBack,   pad, pad, btnW, btnH, TRUE);
    MoveWindow(gApp.btnFwd,    pad + btnW + sc(4), pad, btnW, btnH, TRUE);
    MoveWindow(gApp.btnReload, pad + (btnW + sc(4)) * 2, pad, btnW, btnH, TRUE);

    int editX = pad + (btnW + sc(4)) * 3 + sc(4);
    int rightW = togW + openW + pad * 3;
    MoveWindow(gApp.urlEdit,   editX, pad, std::max(sc(120), w - editX - rightW), btnH, TRUE);
    MoveWindow(gApp.btnToggle, w - openW - togW - pad * 2, pad, togW, btnH, TRUE);
    MoveWindow(gApp.btnOpen,   w - openW - pad, pad, openW, btnH, TRUE);

    MoveWindow(gApp.webHost,   0, tbH, w, std::max(1, h - tbH - stH), TRUE);
    MoveWindow(gApp.statusLbl, pad, h - stH + sc(4), w - pad * 2, stH - sc(6), TRUE);

    if (gApp.webView) gApp.webView->resize();
}

static LRESULT CALLBACK urlEditProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_KEYDOWN && wp == VK_RETURN) {
        wchar_t buf[2048]{};
        GetWindowTextW(hwnd, buf, 2048);
        if (gApp.webView) gApp.webView->navigate(buf);
        return 0;
    }
    return CallWindowProcW(gApp.origEditProc, hwnd, msg, wp, lp);
}

static LRESULT CALLBACK popupWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto *ctrl = reinterpret_cast<ICoreWebView2Controller *>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_SIZE && ctrl) {
        RECT rc{};
        GetClientRect(hwnd, &rc);
        ctrl->put_Bounds(rc);
    } else if (msg == WM_DESTROY && ctrl) {
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        ctrl->Close();
        ctrl->Release();
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static LRESULT CALLBACK mainWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (gApp.webView) gApp.webView->handleMainWindowMessage(msg);

    switch (msg) {
        case WM_SIZE:
            layoutChildren();
            return 0;
        case WM_MOVE:
        case WM_SHOWWINDOW:
        case WM_EXITSIZEMOVE:
            PluginHost::shared().syncAllWindowPositions();
            break;
        case WM_COMMAND: {
            int id = LOWORD(wp);
            if (std::getenv("MACFLASH_DEBUG")) {
                std::fprintf(stderr, "[UI] WM_COMMAND id=%d notify=%d\n", id, (int)HIWORD(wp));
            }
            if (id == ID_BTN_BACK && gApp.webView) gApp.webView->goBack();
            else if (id == ID_BTN_FWD && gApp.webView) gApp.webView->goForward();
            else if (id == ID_BTN_RELOAD && gApp.webView) gApp.webView->reload();
            else if (id == ID_BTN_TOGGLE) {
                bool next = !PluginHost::shared().isManualHidden();
                PluginHost::shared().setManualHidden(next);
                SetWindowTextW(gApp.btnToggle, next ? L"Show Flash" : L"Hide Flash");
            } else if (id == ID_BTN_OPEN && gApp.webView) {
                wchar_t fileBuf[MAX_PATH]{};
                OPENFILENAMEW ofn{};
                ofn.lStructSize = sizeof(ofn);
                ofn.hwndOwner = hwnd;
                ofn.lpstrFilter = L"Flash / HTML (*.swf;*.html;*.htm)\0*.swf;*.html;*.htm\0All Files (*.*)\0*.*\0";
                ofn.lpstrFile = fileBuf;
                ofn.nMaxFile = MAX_PATH;
                ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
                if (GetOpenFileNameW(&ofn)) {
                    gApp.webView->navigate(fileBuf);
                }
            }
            return 0;
        }
        case WM_DESTROY:
            PluginHost::shared().stop();
            gApp.webView.reset();
            gApp.netProxy.reset();
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static void setupConsoleLogging(bool forceNewConsole) {
    if (GetConsoleWindow() != nullptr) {
        SetConsoleOutputCP(CP_UTF8);
        setvbuf(stdout, nullptr, _IONBF, 0);
        setvbuf(stderr, nullptr, _IONBF, 0);
        return;
    }
    bool attached = forceNewConsole ? (AllocConsole() != 0) : (AttachConsole(ATTACH_PARENT_PROCESS) != 0);
    if (attached) {
        FILE *fp = nullptr;
        freopen_s(&fp, "CONOUT$", "w", stdout);
        freopen_s(&fp, "CONOUT$", "w", stderr);
        SetConsoleOutputCP(CP_UTF8);
        setvbuf(stdout, nullptr, _IONBF, 0);
        setvbuf(stderr, nullptr, _IONBF, 0);
    }
}

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, LPWSTR, int nCmdShow) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    std::wstring initialUrl;
    std::wstring pluginPath;
    bool forceConsole = false;
    int argc = 0;
    LPWSTR *argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    for (int i = 1; i < argc; i++) {
        if (wcscmp(argv[i], L"--plugin") == 0 && i + 1 < argc) pluginPath = argv[++i];
        else if (wcscmp(argv[i], L"--console") == 0) forceConsole = true;
        else if (argv[i][0] != L'-' && initialUrl.empty()) initialUrl = argv[i];
    }
    if (argv) LocalFree(argv);

    setupConsoleLogging(forceConsole);
    std::fprintf(stderr, "[TFB] TinyFlashBrowser starting...\n");

    if (pluginPath.empty()) pluginPath = PluginHost::findDefaultPluginDll();
    std::fprintf(stderr, "[TFB] Plugin DLL: %s\n", pluginPath.empty() ? "(not found)" : wideToUtf8(pluginPath).c_str());

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = mainWndProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    wc.lpszClassName = L"TinyFlashMainWindow";
    RegisterClassExW(&wc);

    WNDCLASSEXW pwc{};
    pwc.cbSize = sizeof(pwc);
    pwc.lpfnWndProc = popupWndProc;
    pwc.hInstance = hInst;
    pwc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    pwc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    pwc.lpszClassName = L"TinyFlashPopupWindow";
    RegisterClassExW(&pwc);

    WNDCLASSEXW hwc{};
    hwc.cbSize = sizeof(hwc);
    hwc.lpfnWndProc = DefWindowProcW;
    hwc.hInstance = hInst;
    hwc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    hwc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    hwc.lpszClassName = L"TinyFlashWebHost";
    RegisterClassExW(&hwc);

    gApp.mainHwnd = CreateWindowExW(0, L"TinyFlashMainWindow",
                                    L"Tiny Flash Browser (Windows WebView2 + Native NPAPI)",
                                    WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, CW_USEDEFAULT, CW_USEDEFAULT, 1120, 800,
                                    nullptr, nullptr, hInst, nullptr);

    HFONT uiFont = (HFONT)GetStockObject(DEFAULT_GUI_FONT);
    auto mkCtrl = [&](const wchar_t *cls, const wchar_t *txt, DWORD style, int id) {
        HWND h = CreateWindowExW(0, cls, txt, WS_CHILD | WS_VISIBLE | style, 0, 0, 10, 10,
                                 gApp.mainHwnd, (HMENU)(intptr_t)id, hInst, nullptr);
        SendMessageW(h, WM_SETFONT, (WPARAM)uiFont, TRUE);
        return h;
    };

    gApp.btnBack   = mkCtrl(L"BUTTON", L"<", 0, ID_BTN_BACK);
    gApp.btnFwd    = mkCtrl(L"BUTTON", L">", 0, ID_BTN_FWD);
    gApp.btnReload = mkCtrl(L"BUTTON", L"R", 0, ID_BTN_RELOAD);
    gApp.urlEdit   = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
                                     0, 0, 10, 10, gApp.mainHwnd, (HMENU)(intptr_t)ID_EDIT_URL, hInst, nullptr);
    SendMessageW(gApp.urlEdit, WM_SETFONT, (WPARAM)uiFont, TRUE);
    gApp.origEditProc = (WNDPROC)SetWindowLongPtrW(gApp.urlEdit, GWLP_WNDPROC, (LONG_PTR)urlEditProc);

    gApp.btnToggle = mkCtrl(L"BUTTON", L"Hide Flash", 0, ID_BTN_TOGGLE);
    gApp.btnOpen   = mkCtrl(L"BUTTON", L"Open SWF/HTML", 0, ID_BTN_OPEN);
    gApp.webHost   = CreateWindowExW(0, L"TinyFlashWebHost", L"", WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN | WS_CLIPSIBLINGS,
                                     0, 0, 10, 10, gApp.mainHwnd, nullptr, hInst, nullptr);
    gApp.statusLbl = mkCtrl(L"STATIC", L"Initializing WebView2 + Flash NPAPI...", 0, ID_STATUS);

    gApp.netProxy = std::make_unique<NetworkProxy>(PluginHost::shared());
    gApp.webView = std::make_unique<WebViewHost>(gApp.mainHwnd, gApp.webHost, PluginHost::shared(), *gApp.netProxy);

    gApp.netProxy->setCookieCallbacks({
        [](const std::string &u) { return gApp.webView ? gApp.webView->getCookiesSync(u) : ""; },
        [](const std::string &u, const std::string &sc) { if (gApp.webView) gApp.webView->setCookieFromHeaderAsync(u, sc); }
    });

    HostBridgeCallbacks hcb;
    hcb.onFetchURL = [](const std::string &instId, const std::string &url, const std::string &baseURL,
                        const std::string &target, const std::string &method,
                        const std::vector<uint8_t> &postBody, bool wantNotify, uint64_t notifyId) {
        if (!target.empty() && (target == "_self" || target == "_top" || target == "_blank" || target == "_parent")) {
            std::string resolved = NetworkProxy::resolveRelativeURL(url, baseURL);
            if (wantNotify) PluginHost::shared().deliverURLNotify(instId, notifyId, resolved, NPRES_DONE);
            if (gApp.webView) gApp.webView->navigate(utf8ToWide(resolved));
            return;
        }
        if (gApp.netProxy) gApp.netProxy->fetchURL(instId, url, baseURL, method, postBody, wantNotify, notifyId);
    };
    hcb.onEvalJS = [](const std::string &instId, const std::string &script, std::function<void(bool, const JsonValue &)> done) {
        if (gApp.webView) gApp.webView->evalJSAsync(instId, script, std::move(done));
        else done(false, JsonValue::makeObject());
    };
    hcb.onGetCookies = [](const std::string &, const std::string &url) {
        return gApp.webView ? gApp.webView->getCookiesSync(url) : "";
    };
    hcb.onInstanceCountChanged = [](size_t n) {
        std::wstring st = L"NPAPI Ready (" + gApp.pluginName + L") | Flash Instances: " + std::to_wstring(n);
        if (gApp.statusLbl) SetWindowTextW(gApp.statusLbl, st.c_str());
    };

    std::string pluginErr;
    if (pluginPath.empty()) {
        std::fprintf(stderr, "[TFB][ERROR] No NPSWF64*.dll found beside exe or in current directory!\n");
        SetWindowTextW(gApp.statusLbl, L"No NPSWF64*.dll found! Place NPSWF64_*.dll beside exe or run fetch_flash_plugin_win.py");
    } else if (PluginHost::shared().start(pluginPath, gApp.mainHwnd, gApp.webHost, hcb, pluginErr)) {
        auto sl = pluginPath.find_last_of(L"\\/");
        gApp.pluginName = (sl != std::wstring::npos) ? pluginPath.substr(sl + 1) : pluginPath;
        std::fprintf(stderr, "[TFB] NPAPI initialized OK: %s\n", wideToUtf8(gApp.pluginName).c_str());
        SetWindowTextW(gApp.statusLbl, (L"NPAPI Ready (" + gApp.pluginName + L") | Flash Instances: 0").c_str());
    } else {
        std::fprintf(stderr, "[TFB][ERROR] PluginHost::start failed: %s\n", pluginErr.c_str());
        SetWindowTextW(gApp.statusLbl, utf8ToWide("Plugin load error: " + pluginErr).c_str());
    }

    layoutChildren();
    ShowWindow(gApp.mainHwnd, nCmdShow);
    UpdateWindow(gApp.mainHwnd);

    std::wstring shimPath = findShimJsPath();
    std::fprintf(stderr, "[TFB] Using flash_shim.js: %s\n", wideToUtf8(shimPath).c_str());
    if (!gApp.webView->initialize(
        shimPath,
        [](const std::wstring &url) { SetWindowTextW(gApp.urlEdit, url.c_str()); },
        [initialUrl]() {
            if (!initialUrl.empty()) {
                SetWindowTextW(gApp.urlEdit, initialUrl.c_str());
                gApp.webView->navigate(initialUrl);
            } else {
                wchar_t cwd[MAX_PATH]{};
                GetCurrentDirectoryW(MAX_PATH, cwd);
                std::wstring defPage = std::wstring(cwd) + L"\\Tests\\test_page.html";
                if (GetFileAttributesW(defPage.c_str()) != INVALID_FILE_ATTRIBUTES) {
                    gApp.webView->navigate(defPage);
                } else {
                    gApp.webView->navigate(L"https://www.4399.com/flash/zmhj.htm?g=3");
                }
            }
        })) {
        std::fprintf(stderr, "[TFB][ERROR] WebView2 initialize() failed! Is Microsoft Edge WebView2 Runtime installed?\n");
    }

    DWORD uiTid = GetCurrentThreadId();
    DWORD myPid = GetCurrentProcessId();
    std::atomic<uint64_t> uiMsgCount{0};
    std::atomic<bool> watchdogStop{false};
    std::thread watchdog;
    if (std::getenv("MACFLASH_DEBUG")) {
        watchdog = std::thread([&uiMsgCount, &watchdogStop, uiTid, myPid]() {
            uint64_t lastCount = 0;
            int printed = 0;
            while (!watchdogStop.load() && printed < 15) {
                Sleep(2000);
                if (watchdogStop.load()) break;
                uint64_t cur = uiMsgCount.load();
                uint64_t delta = cur - lastCount;
                lastCount = cur;
                GUITHREADINFO gti{};
                gti.cbSize = sizeof(gti);
                GetGUIThreadInfo(uiTid, &gti);
                POINT pt{};
                GetCursorPos(&pt);
                HWND underMouse = WindowFromPoint(pt);
                wchar_t umCls[64]{};
                if (underMouse) GetClassNameW(underMouse, umCls, 63);
                HWND fg = GetForegroundWindow();
                wchar_t fgCls[64]{};
                if (fg) GetClassNameW(fg, fgCls, 63);
                RECT mr{};
                if (gApp.mainHwnd) GetWindowRect(gApp.mainHwnd, &mr);
                std::fprintf(stderr,
                    "[WATCHDOG] msgs/2s=%llu stage=%s(%llums) en=%d vis=%d rect=(%ld,%ld)-(%ld,%ld) fg=%p(%s) act=%p foc=%p cap=%p flags=0x%lx mouse=(%ld,%ld)->%p(%s)\n",
                    (unsigned long long)delta, PluginHost::getTraceStage(),
                    (unsigned long long)PluginHost::getTraceStageMs(),
                    gApp.mainHwnd ? (int)IsWindowEnabled(gApp.mainHwnd) : -1,
                    gApp.mainHwnd ? (int)IsWindowVisible(gApp.mainHwnd) : -1,
                    mr.left, mr.top, mr.right, mr.bottom,
                    (void *)fg, wideToUtf8(fgCls).c_str(),
                    (void *)gti.hwndActive, (void *)gti.hwndFocus, (void *)gti.hwndCapture,
                    (unsigned long)gti.flags,
                    pt.x, pt.y, (void *)underMouse, wideToUtf8(umCls).c_str());
                if (printed == 1) {
                    EnumWindows([](HWND h, LPARAM lp) -> BOOL {
                        DWORD pid = 0;
                        GetWindowThreadProcessId(h, &pid);
                        if (pid == (DWORD)lp && IsWindowVisible(h)) {
                            wchar_t c[64]{}, t[64]{};
                            GetClassNameW(h, c, 63);
                            GetWindowTextW(h, t, 63);
                            RECT r{};
                            GetWindowRect(h, &r);
                            std::fprintf(stderr, "[WATCHDOG][WIN] hwnd=%p owner=%p cls=%s txt='%s' rect=(%ld,%ld)-(%ld,%ld) style=0x%lx ex=0x%lx\n",
                                         (void *)h, (void *)GetWindow(h, GW_OWNER),
                                         wideToUtf8(c).c_str(), wideToUtf8(t).c_str(),
                                         r.left, r.top, r.right, r.bottom,
                                         (unsigned long)GetWindowLongW(h, GWL_STYLE),
                                         (unsigned long)GetWindowLongW(h, GWL_EXSTYLE));
                        }
                        return TRUE;
                    }, (LPARAM)myPid);
                }
                printed++;
            }
        });
    }

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        uiMsgCount.fetch_add(1, std::memory_order_relaxed);
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    watchdogStop.store(true);
    if (watchdog.joinable()) watchdog.join();
    CoUninitialize();
    return 0;
}
