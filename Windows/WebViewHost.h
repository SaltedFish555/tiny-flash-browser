#pragma once

#include <windows.h>
#include <objbase.h>
#include <unknwn.h>
#include <eventtoken.h>
#include <WebView2.h>
#include <string>
#include <map>
#include <mutex>
#include <functional>
#include <vector>
#include "PluginHost.h"
#include "NetworkProxy.h"

namespace tfb {

class WebViewHost {
public:
    WebViewHost(HWND mainHwnd, HWND webHostHwnd, PluginHost &pluginHost, NetworkProxy &netProxy);
    ~WebViewHost();

    bool initialize(const std::wstring &shimJsPath,
                    std::function<void(const std::wstring &)> onUrlChanged,
                    std::function<void()> onReady);
    void resize();
    void navigate(const std::wstring &urlOrPath);
    void loadLocalSwf(const std::wstring &swfPath);
    void goBack();
    void goForward();
    void reload();

    // Called from NetworkProxy or PluginThread to access WebView2 cookies
    std::string getCookiesSync(const std::string &url);
    void setCookieFromHeaderAsync(const std::string &url, const std::string &setCookieHeader);

    // Called from PluginThread to execute JS in the exact frame that owns `instanceId`
    void evalJSAsync(const std::string &instanceId, const std::string &script,
                     std::function<void(bool, const JsonValue &)> done);

    void handleMainWindowMessage(UINT msg);

private:
    void handleWebMessage(const std::wstring &jsonMsg, ICoreWebView2Frame2 *sourceFrame);
    void handleDialogOpening(ICoreWebView2ScriptDialogOpeningEventArgs *args);
    void handleNewWindow(ICoreWebView2NewWindowRequestedEventArgs *args);
    void attachSubFrame(ICoreWebView2Frame *frame);
    void clearAllInstances();
    void postToUI(std::function<void()> fn);

    HWND mainHwnd_ = nullptr;
    HWND webHostHwnd_ = nullptr;
    DWORD uiThreadId_ = 0;
    PluginHost &pluginHost_;
    NetworkProxy &netProxy_;

    ICoreWebView2Environment *env_ = nullptr;
    ICoreWebView2Controller *controller_ = nullptr;
    ICoreWebView2 *webview_ = nullptr;
    ICoreWebView2CookieManager *cookieMgr_ = nullptr;

    std::wstring shimJs_;
    std::wstring pendingUrl_;
    std::function<void(const std::wstring &)> onUrlChanged_;
    std::function<void()> onReady_;

    struct InstEntry {
        std::string instanceId;
        std::string srcURL;
        std::string pageURL;
        ICoreWebView2Frame2 *frame = nullptr; // nullptr means main frame
    };
    std::map<std::string, InstEntry> instances_;

    std::mutex uiTaskMu_;
    std::vector<std::function<void()>> uiTasks_;

    struct CachedCookie {
        std::string value;
        ULONGLONG tsMs = 0;
    };
    std::mutex cookieCacheMu_;
    std::map<std::string, CachedCookie> cookieCache_;
};

} // namespace tfb
