#pragma once

#include <windows.h>
#include <string>
#include <vector>
#include <functional>
#include <atomic>

namespace tfb {

class PluginHost;

struct CookieSyncCallbacks {
    std::function<std::string(const std::string &url)> getCookiesForUrl;
    std::function<void(const std::string &url, const std::string &setCookieHeader)> setCookieFromHeader;
};

class NetworkProxy {
public:
    explicit NetworkProxy(PluginHost &host);
    ~NetworkProxy();

    void setCookieCallbacks(const CookieSyncCallbacks &cb) { cookieCb_ = cb; }

    void fetchURL(const std::string &instanceId,
                  const std::string &url,
                  const std::string &baseURL,
                  const std::string &method,
                  const std::vector<uint8_t> &postBody,
                  bool wantNotify,
                  uint64_t notifyId);

    static std::string resolveRelativeURL(const std::string &url, const std::string &baseURL);
    static std::string guessMimeType(const std::string &urlOrPath);

private:
    void runFetchThread(std::string streamId, std::string instanceId, std::string resolvedUrl,
                        std::string referer, std::string method, std::vector<uint8_t> postBody,
                        bool wantNotify, uint64_t notifyId);
    void streamLocalFile(const std::string &streamId, const std::string &instanceId,
                         const std::string &fileUrl, bool wantNotify, uint64_t notifyId);

    PluginHost &host_;
    CookieSyncCallbacks cookieCb_;
    std::atomic<uint64_t> streamSeq_{1};
};

} // namespace tfb
