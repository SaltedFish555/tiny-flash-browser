#include "NetworkProxy.h"
#include "PluginHost.h"
#include "SimpleJson.h"
#include <winhttp.h>
#include <shlwapi.h>
#include <algorithm>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <thread>

namespace tfb {

static constexpr const wchar_t *kWinHttpUA =
    L"Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/120.0.0.0 Safari/537.36";

NetworkProxy::NetworkProxy(PluginHost &host) : host_(host) {}
NetworkProxy::~NetworkProxy() = default;

std::string NetworkProxy::guessMimeType(const std::string &urlOrPath) {
    std::string clean = urlOrPath;
    auto q = clean.find_first_of("?#");
    if (q != std::string::npos) clean = clean.substr(0, q);
    auto dot = clean.find_last_of('.');
    if (dot == std::string::npos) return "application/octet-stream";
    std::string ext = clean.substr(dot + 1);
    std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);
    if (ext == "swf")  return "application/x-shockwave-flash";
    if (ext == "xml")  return "application/xml";
    if (ext == "json") return "application/json";
    if (ext == "txt")  return "text/plain";
    if (ext == "html" || ext == "htm") return "text/html";
    if (ext == "js")   return "application/javascript";
    if (ext == "css")  return "text/css";
    if (ext == "png")  return "image/png";
    if (ext == "jpg" || ext == "jpeg") return "image/jpeg";
    if (ext == "gif")  return "image/gif";
    if (ext == "mp3")  return "audio/mpeg";
    if (ext == "mp4")  return "video/mp4";
    return "application/octet-stream";
}

std::string NetworkProxy::resolveRelativeURL(const std::string &url, const std::string &baseURL) {
    if (url.empty()) return "";
    std::string cand = url;
    if (cand.rfind("//", 0) == 0) {
        std::string scheme = "https";
        auto p = baseURL.find("://");
        if (p != std::string::npos) scheme = baseURL.substr(0, p);
        cand = scheme + ":" + cand;
    }
    if (cand.find("://") != std::string::npos || baseURL.empty()) return cand;

    std::wstring wBase = utf8ToWide(baseURL);
    std::wstring wRel = utf8ToWide(cand);
    DWORD outLen = 4096;
    std::wstring out(outLen, L'\0');
    if (SUCCEEDED(UrlCombineW(wBase.c_str(), wRel.c_str(), &out[0], &outLen, URL_ESCAPE_UNSAFE))) {
        out.resize(outLen);
        return wideToUtf8(out);
    }
    return cand;
}

static void parseNPAPIPost(const std::vector<uint8_t> &raw,
                           std::vector<std::pair<std::string, std::string>> &outHeaders,
                           std::vector<uint8_t> &outBody) {
    if (raw.empty()) return;
    size_t scan = std::min<size_t>(raw.size(), 8192);
    size_t sepPos = std::string::npos;
    size_t sepLen = 0;
    for (size_t i = 0; i + 1 < scan; i++) {
        if (i + 3 < scan && raw[i] == '\r' && raw[i+1] == '\n' && raw[i+2] == '\r' && raw[i+3] == '\n') {
            sepPos = i; sepLen = 4; break;
        }
        if (raw[i] == '\n' && raw[i+1] == '\n') {
            sepPos = i; sepLen = 2; break;
        }
    }

    bool okHeaders = false;
    if (sepPos != std::string::npos && sepPos > 0) {
        std::string hdrBlock((const char *)raw.data(), sepPos);
        std::istringstream iss(hdrBlock);
        std::string line;
        std::vector<std::pair<std::string, std::string>> parsed;
        bool valid = true;
        while (std::getline(iss, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line.empty()) continue;
            auto colon = line.find(':');
            if (colon == std::string::npos || colon == 0) { valid = false; break; }
            std::string k = line.substr(0, colon);
            std::string v = line.substr(colon + 1);
            while (!v.empty() && (v.front() == ' ' || v.front() == '\t')) v.erase(v.begin());
            if (k.find(' ') != std::string::npos || k.find('\t') != std::string::npos) { valid = false; break; }
            parsed.push_back({k, v});
        }
        if (valid && !parsed.empty()) {
            okHeaders = true;
            for (const auto &kv : parsed) {
                std::string lk = kv.first;
                std::transform(lk.begin(), lk.end(), lk.begin(), ::tolower);
                if (lk != "content-length") outHeaders.push_back(kv);
            }
            size_t bodyStart = sepPos + sepLen;
            if (bodyStart < raw.size()) {
                outBody.assign(raw.begin() + bodyStart, raw.end());
            }
        }
    }

    if (!okHeaders) {
        outBody = raw;
        outHeaders.push_back({"Content-Type", "application/x-www-form-urlencoded"});
    }
}

void NetworkProxy::fetchURL(const std::string &instanceId,
                            const std::string &url,
                            const std::string &baseURL,
                            const std::string &method,
                            const std::vector<uint8_t> &postBody,
                            bool wantNotify,
                            uint64_t notifyId) {
    std::string resolved = resolveRelativeURL(url, baseURL);
    if (resolved.empty()) {
        if (wantNotify) host_.deliverURLNotify(instanceId, notifyId, url, NPRES_NETWORK_ERR);
        return;
    }
    std::string sid = "st_" + std::to_string(streamSeq_.fetch_add(1));

    std::thread(&NetworkProxy::runFetchThread, this,
                sid, instanceId, resolved, baseURL, method, postBody, wantNotify, notifyId).detach();
}

void NetworkProxy::streamLocalFile(const std::string &streamId, const std::string &instanceId,
                                   const std::string &fileUrl, bool wantNotify, uint64_t notifyId) {
    std::wstring wUrl = utf8ToWide(fileUrl);
    wchar_t pathBuf[MAX_PATH * 2]{};
    DWORD len = MAX_PATH * 2;
    std::wstring localPath;
    if (SUCCEEDED(PathCreateFromUrlW(wUrl.c_str(), pathBuf, &len, 0))) {
        localPath = pathBuf;
    } else if (fileUrl.rfind("file:///", 0) == 0) {
        localPath = utf8ToWide(fileUrl.substr(8));
    } else {
        localPath = wUrl;
    }

    std::ifstream ifs(localPath.c_str(), std::ios::binary);
    if (!ifs) {
        if (wantNotify) host_.deliverURLNotify(instanceId, notifyId, fileUrl, NPRES_NETWORK_ERR);
        return;
    }
    std::vector<uint8_t> data((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    std::string mime = guessMimeType(fileUrl);
    std::string hdrs = "HTTP/1.1 200 OK\r\nContent-Type: " + mime +
                       "\r\nContent-Length: " + std::to_string(data.size()) + "\r\n\r\n";

    host_.deliverStreamOpen(instanceId, streamId, fileUrl, mime, (uint32_t)data.size(), hdrs, wantNotify, notifyId);
    const size_t kChunk = 65536;
    for (size_t off = 0; off < data.size(); off += kChunk) {
        size_t n = std::min(kChunk, data.size() - off);
        host_.deliverStreamData(instanceId, streamId, std::vector<uint8_t>(data.begin() + off, data.begin() + off + n));
    }
    host_.deliverStreamEnd(instanceId, streamId, NPRES_DONE);
}

void NetworkProxy::runFetchThread(std::string streamId, std::string instanceId, std::string resolvedUrl,
                                  std::string referer, std::string method, std::vector<uint8_t> postBody,
                                  bool wantNotify, uint64_t notifyId) {
    if (resolvedUrl.rfind("file://", 0) == 0 || (resolvedUrl.size() > 2 && resolvedUrl[1] == ':')) {
        streamLocalFile(streamId, instanceId, resolvedUrl, wantNotify, notifyId);
        return;
    }

    std::wstring wUrl = utf8ToWide(resolvedUrl);
    URL_COMPONENTSW uc{};
    uc.dwStructSize = sizeof(uc);
    wchar_t hostBuf[512]{}, pathBuf[4096]{};
    uc.lpszHostName = hostBuf; uc.dwHostNameLength = 512;
    uc.lpszUrlPath = pathBuf;  uc.dwUrlPathLength = 4096;
    if (!WinHttpCrackUrl(wUrl.c_str(), (DWORD)wUrl.size(), 0, &uc)) {
        if (wantNotify) host_.deliverURLNotify(instanceId, notifyId, resolvedUrl, NPRES_NETWORK_ERR);
        return;
    }

    HINTERNET hSession = WinHttpOpen(kWinHttpUA, WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                     WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hSession) {
        if (wantNotify) host_.deliverURLNotify(instanceId, notifyId, resolvedUrl, NPRES_NETWORK_ERR);
        return;
    }
    HINTERNET hConnect = WinHttpConnect(hSession, hostBuf, uc.nPort, 0);
    DWORD reqFlags = (uc.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
    std::wstring wMethod = utf8ToWide(method.empty() ? "GET" : method);
    HINTERNET hRequest = hConnect ? WinHttpOpenRequest(hConnect, wMethod.c_str(), pathBuf, nullptr,
                                                       WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, reqFlags) : nullptr;
    if (!hRequest) {
        if (hConnect) WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        if (wantNotify) host_.deliverURLNotify(instanceId, notifyId, resolvedUrl, NPRES_NETWORK_ERR);
        return;
    }

    std::vector<std::pair<std::string, std::string>> extraHeaders;
    std::vector<uint8_t> finalBody;
    if (method == "POST" && !postBody.empty()) {
        parseNPAPIPost(postBody, extraHeaders, finalBody);
    }

    bool hasReferer = false;
    std::wstring hdrBlock;
    for (const auto &kv : extraHeaders) {
        std::string lk = kv.first;
        std::transform(lk.begin(), lk.end(), lk.begin(), ::tolower);
        if (lk == "referer") hasReferer = true;
        hdrBlock += utf8ToWide(kv.first + ": " + kv.second + "\r\n");
    }
    if (!hasReferer && !referer.empty()) {
        hdrBlock += utf8ToWide("Referer: " + referer + "\r\n");
    }
    if (cookieCb_.getCookiesForUrl) {
        std::string cookies = cookieCb_.getCookiesForUrl(resolvedUrl);
        if (!cookies.empty()) {
            hdrBlock += utf8ToWide("Cookie: " + cookies + "\r\n");
        }
    }
    if (!hdrBlock.empty()) {
        WinHttpAddRequestHeaders(hRequest, hdrBlock.c_str(), (DWORD)hdrBlock.size(), WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE);
    }

    if (std::getenv("MACFLASH_DEBUG")) {
        std::fprintf(stderr, "[WinHost][NET] %s %s (post=%zu)\n", method.c_str(), resolvedUrl.c_str(), finalBody.size());
    }

    BOOL sent = WinHttpSendRequest(hRequest, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                                   finalBody.empty() ? WINHTTP_NO_REQUEST_DATA : finalBody.data(),
                                   (DWORD)finalBody.size(), (DWORD)finalBody.size(), 0);
    if (!sent || !WinHttpReceiveResponse(hRequest, nullptr)) {
        std::fprintf(stderr, "[NET][ERROR] %s %s failed (GetLastError=%lu)\n",
                     method.c_str(), resolvedUrl.c_str(), (unsigned long)GetLastError());
        WinHttpCloseHandle(hRequest);
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        if (wantNotify) host_.deliverURLNotify(instanceId, notifyId, resolvedUrl, NPRES_NETWORK_ERR);
        return;
    }

    // Query raw response headers + content length + content type + Set-Cookie
    DWORD rawLen = 0;
    WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_RAW_HEADERS_CRLF, WINHTTP_HEADER_NAME_BY_INDEX, nullptr, &rawLen, WINHTTP_NO_HEADER_INDEX);
    std::string rawHdrsUtf8;
    if (rawLen > 0) {
        std::wstring rawW(rawLen / sizeof(wchar_t), L'\0');
        if (WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_RAW_HEADERS_CRLF, WINHTTP_HEADER_NAME_BY_INDEX, &rawW[0], &rawLen, WINHTTP_NO_HEADER_INDEX)) {
            rawHdrsUtf8 = wideToUtf8(rawW);
        }
    }

    if (cookieCb_.setCookieFromHeader) {
        DWORD idx = 0;
        while (true) {
            DWORD cLen = 0;
            WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_SET_COOKIE, WINHTTP_HEADER_NAME_BY_INDEX, nullptr, &cLen, &idx);
            if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || cLen == 0) break;
            std::wstring cw(cLen / sizeof(wchar_t), L'\0');
            if (!WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_SET_COOKIE, WINHTTP_HEADER_NAME_BY_INDEX, &cw[0], &cLen, &idx)) break;
            cookieCb_.setCookieFromHeader(resolvedUrl, wideToUtf8(cw));
        }
    }

    DWORD contentLen = 0, clSz = sizeof(contentLen);
    WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_CONTENT_LENGTH | WINHTTP_QUERY_FLAG_NUMBER,
                        WINHTTP_HEADER_NAME_BY_INDEX, &contentLen, &clSz, WINHTTP_NO_HEADER_INDEX);

    std::string mime = guessMimeType(resolvedUrl);
    DWORD ctLen = 0;
    WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_CONTENT_TYPE, WINHTTP_HEADER_NAME_BY_INDEX, nullptr, &ctLen, WINHTTP_NO_HEADER_INDEX);
    if (ctLen > 0) {
        std::wstring ctW(ctLen / sizeof(wchar_t), L'\0');
        if (WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_CONTENT_TYPE, WINHTTP_HEADER_NAME_BY_INDEX, &ctW[0], &ctLen, WINHTTP_NO_HEADER_INDEX)) {
            std::string ct = wideToUtf8(ctW);
            auto semi = ct.find(';');
            if (semi != std::string::npos) ct = ct.substr(0, semi);
            while (!ct.empty() && (ct.back() == '\0' || ct.back() == ' ')) ct.pop_back();
            if (!ct.empty()) mime = ct;
        }
    }

    host_.deliverStreamOpen(instanceId, streamId, resolvedUrl, mime, contentLen, rawHdrsUtf8, wantNotify, notifyId);

    size_t totalRead = 0;
    std::vector<uint8_t> buf(65536);
    DWORD avail = 0;
    while (WinHttpQueryDataAvailable(hRequest, &avail) && avail > 0) {
        DWORD toRead = std::min<DWORD>(avail, (DWORD)buf.size());
        DWORD readBytes = 0;
        if (!WinHttpReadData(hRequest, buf.data(), toRead, &readBytes) || readBytes == 0) break;
        totalRead += readBytes;
        host_.deliverStreamData(instanceId, streamId, std::vector<uint8_t>(buf.begin(), buf.begin() + readBytes));
    }
    if (std::getenv("MACFLASH_DEBUG")) {
        std::fprintf(stderr, "[WinHost][NET-DONE] %s bytes=%zu\n", resolvedUrl.c_str(), totalRead);
    }
    host_.deliverStreamEnd(instanceId, streamId, NPRES_DONE);

    WinHttpCloseHandle(hRequest);
    WinHttpCloseHandle(hConnect);
    WinHttpCloseHandle(hSession);
}

} // namespace tfb
