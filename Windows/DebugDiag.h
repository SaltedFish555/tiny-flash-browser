#pragma once
// Debug-only diagnostics (enabled by MACFLASH_DEBUG=1, which Windows/run.bat sets):
//  - tee stderr into a log file (so long logs can be uploaded instead of pasted)
//  - UI-thread message statistics + every mouse click / key press reaching our queue
//  - watchdog thread probing WebView2 hang, overlays, focus/capture state
#include <windows.h>
#include <io.h>
#include <fcntl.h>
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>
#include "SimpleJson.h"
#include "PluginHost.h"

namespace tfb::diag {

inline bool enabled() {
    static bool e = std::getenv("MACFLASH_DEBUG") != nullptr;
    return e;
}

inline std::string clsOf(HWND h) {
    wchar_t c[64]{};
    if (h) GetClassNameW(h, c, 63);
    return wideToUtf8(c);
}

inline DWORD pidOf(HWND h) {
    DWORD pid = 0;
    if (h) GetWindowThreadProcessId(h, &pid);
    return pid;
}

inline LONG WINAPI unhandledExceptionHandler(EXCEPTION_POINTERS *ep) {
    DWORD code = (ep && ep->ExceptionRecord) ? ep->ExceptionRecord->ExceptionCode : 0;
    void *addr = (ep && ep->ExceptionRecord) ? ep->ExceptionRecord->ExceptionAddress : nullptr;
    HMODULE mod = nullptr;
    wchar_t modPath[MAX_PATH]{};
    uintptr_t offset = 0;
    if (addr && GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                   (LPCWSTR)addr, &mod) && mod) {
        GetModuleFileNameW(mod, modPath, MAX_PATH);
        offset = (uintptr_t)addr - (uintptr_t)mod;
    }
    std::fprintf(stderr, "[CRASH] code=0x%08lX addr=%p mod=%s+0x%llX stage=%s\n",
                 (unsigned long)code, addr, wideToUtf8(modPath).c_str(),
                 (unsigned long long)offset, PluginHost::getTraceStage());
    std::fflush(stderr);
    Sleep(150);
    return EXCEPTION_EXECUTE_HANDLER;
}

inline void installCrashHandler() {
    SetUnhandledExceptionFilter(unhandledExceptionHandler);
}

// Redirect CRT stderr into a pipe; a reader thread copies it to the console AND the log file.
inline void startTee(const wchar_t *path) {
    HANDLE con = GetStdHandle(STD_ERROR_HANDLE);
    HANDLE conDup = nullptr;
    if (con && con != INVALID_HANDLE_VALUE) {
        DuplicateHandle(GetCurrentProcess(), con, GetCurrentProcess(), &conDup, 0, FALSE, DUPLICATE_SAME_ACCESS);
    }
    HANDLE file = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                              CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    HANDLE rd = nullptr, wr = nullptr;
    if (!CreatePipe(&rd, &wr, nullptr, 1 << 16)) return;
    int fd = _open_osfhandle((intptr_t)wr, _O_WRONLY | _O_BINARY);
    if (fd < 0) return;
    if (_fileno(stderr) < 0) {
        FILE *fp = nullptr;
        freopen_s(&fp, "NUL", "w", stderr);
    }
    std::fflush(stderr);
    if (_dup2(fd, _fileno(stderr)) != 0) return;
    setvbuf(stderr, nullptr, _IONBF, 0);
    std::thread([rd, conDup, file]() {
        char buf[8192];
        DWORD n = 0, w = 0;
        while (ReadFile(rd, buf, sizeof(buf), &n, nullptr) && n > 0) {
            if (conDup) WriteFile(conDup, buf, n, &w, nullptr);
            if (file != INVALID_HANDLE_VALUE) WriteFile(file, buf, n, &w, nullptr);
        }
    }).detach();
}

// Called for every message retrieved by the top-level GetMessageW loop (UI thread only).
inline void noteUiMessage(const MSG &m) {
    if (!enabled()) return;
    static ULONGLONG start = GetTickCount64();
    static std::unordered_map<UINT, std::pair<uint32_t, HWND>> counts;
    static uint32_t mouseMoves = 0;
    static int statsPrinted = 0;

    UINT id = m.message;
    bool isClick = (id >= WM_LBUTTONDOWN && id <= WM_MBUTTONDBLCLK) ||
                   (id >= WM_NCLBUTTONDOWN && id <= WM_NCMBUTTONDBLCLK);
    if (id == WM_MOUSEMOVE || id == WM_NCMOUSEMOVE) {
        mouseMoves++;
    } else if (isClick || id == WM_KEYDOWN || id == WM_SYSKEYDOWN) {
        std::fprintf(stderr, "[INPUT] msg=0x%04X hwnd=%p(%s) pt=(%ld,%ld)\n",
                     id, (void *)m.hwnd, clsOf(m.hwnd).c_str(), m.pt.x, m.pt.y);
    }
    auto &e = counts[id];
    e.first++;
    e.second = m.hwnd;

    ULONGLONG now = GetTickCount64();
    if (now - start < 2000) return;
    if (statsPrinted++ < 30) {
        std::vector<std::pair<UINT, std::pair<uint32_t, HWND>>> v(counts.begin(), counts.end());
        std::sort(v.begin(), v.end(), [](const auto &a, const auto &b) { return a.second.first > b.second.first; });
        std::string s;
        for (size_t i = 0; i < v.size() && i < 4; i++) {
            char b[160];
            std::snprintf(b, sizeof(b), " 0x%04X x%u(%s)", v[i].first, v[i].second.first, clsOf(v[i].second.second).c_str());
            s += b;
        }
        std::fprintf(stderr, "[UI-STATS] top:%s mouseMoves=%u\n", s.c_str(), mouseMoves);
    }
    counts.clear();
    mouseMoves = 0;
    start = now;
}

inline void dumpWindows(DWORD myPid, HWND webHost) {
    EnumWindows([](HWND h, LPARAM lp) -> BOOL {
        if (pidOf(h) == (DWORD)lp && IsWindowVisible(h)) {
            wchar_t t[64]{};
            GetWindowTextW(h, t, 63);
            RECT r{};
            GetWindowRect(h, &r);
            std::fprintf(stderr, "[WATCHDOG][WIN] hwnd=%p owner=%p cls=%s txt='%s' rect=(%ld,%ld)-(%ld,%ld) style=0x%lx ex=0x%lx\n",
                         (void *)h, (void *)GetWindow(h, GW_OWNER), clsOf(h).c_str(), wideToUtf8(t).c_str(),
                         r.left, r.top, r.right, r.bottom,
                         (unsigned long)GetWindowLongW(h, GWL_STYLE), (unsigned long)GetWindowLongW(h, GWL_EXSTYLE));
        }
        return TRUE;
    }, (LPARAM)myPid);
    if (!webHost) return;
    EnumChildWindows(webHost, [](HWND h, LPARAM) -> BOOL {
        RECT r{};
        GetWindowRect(h, &r);
        std::fprintf(stderr, "[WATCHDOG][WVCHILD] hwnd=%p parent=%p cls=%s pid=%lu vis=%d rect=(%ld,%ld)-(%ld,%ld)\n",
                     (void *)h, (void *)GetParent(h), clsOf(h).c_str(), (unsigned long)pidOf(h),
                     (int)IsWindowVisible(h), r.left, r.top, r.right, r.bottom);
        return TRUE;
    }, 0);
}

// probeHwnd: a toolbar control; we check what window is actually hit at its center.
inline std::thread startWatchdog(HWND mainHwnd, HWND webHost, HWND probeHwnd,
                                 std::atomic<uint64_t> *msgCount, std::atomic<bool> *stop) {
    if (!enabled()) return std::thread();
    DWORD uiTid = GetCurrentThreadId();
    DWORD myPid = GetCurrentProcessId();
    return std::thread([=]() {
        uint64_t lastCount = 0;
        for (int printed = 0; printed < 30 && !stop->load(); printed++) {
            Sleep(2000);
            if (stop->load()) break;
            uint64_t cur = msgCount->load();
            uint64_t delta = cur - lastCount;
            lastCount = cur;

            GUITHREADINFO gti{};
            gti.cbSize = sizeof(gti);
            GetGUIThreadInfo(uiTid, &gti);
            POINT pt{};
            GetCursorPos(&pt);
            HWND underMouse = WindowFromPoint(pt);
            HWND fg = GetForegroundWindow();

            // Is our own UI thread answering sent messages?
            DWORD_PTR res = 0;
            ULONGLONG t0 = GetTickCount64();
            BOOL selfOk = SendMessageTimeoutW(mainHwnd, WM_NULL, 0, 0, SMTO_ABORTIFHUNG, 1500, &res) != 0;
            ULONGLONG selfMs = GetTickCount64() - t0;

            // Is WebView2's browser-process window (cross-process child) answering?
            HWND wv = webHost ? GetWindow(webHost, GW_CHILD) : nullptr;
            t0 = GetTickCount64();
            BOOL wvOk = wv ? (SendMessageTimeoutW(wv, WM_NULL, 0, 0, SMTO_ABORTIFHUNG, 1500, &res) != 0) : FALSE;
            ULONGLONG wvMs = GetTickCount64() - t0;

            // What is hit at the center of the URL edit box (detects invisible overlays)?
            RECT pr{};
            HWND probeHit = nullptr;
            if (probeHwnd && GetWindowRect(probeHwnd, &pr)) {
                POINT c{(pr.left + pr.right) / 2, (pr.top + pr.bottom) / 2};
                probeHit = WindowFromPoint(c);
            }

            std::fprintf(stderr,
                "[WATCHDOG] t=%ds msgs/2s=%llu stage=%s(%llums) en=%d fg=%s(pid%lu) act=%p foc=%p(%s) cap=%p flags=0x%lx "
                "mouse=(%ld,%ld)->%s(pid%lu) selfSend=%d(%llums) wv=%s(pid%lu) wvSend=%d(%llums) editHit=%s%s\n",
                (printed + 1) * 2, (unsigned long long)delta, PluginHost::getTraceStage(),
                (unsigned long long)PluginHost::getTraceStageMs(),
                (int)IsWindowEnabled(mainHwnd), clsOf(fg).c_str(), (unsigned long)pidOf(fg),
                (void *)gti.hwndActive, (void *)gti.hwndFocus, clsOf(gti.hwndFocus).c_str(),
                (void *)gti.hwndCapture, (unsigned long)gti.flags,
                pt.x, pt.y, clsOf(underMouse).c_str(), (unsigned long)pidOf(underMouse),
                (int)selfOk, (unsigned long long)selfMs,
                clsOf(wv).c_str(), (unsigned long)pidOf(wv), (int)wvOk, (unsigned long long)wvMs,
                clsOf(probeHit).c_str(), (probeHit == probeHwnd ? "(OK)" : "(BLOCKED!)"));
            if (printed == 0 || printed == 5) dumpWindows(myPid, webHost);
        }
    });
}

} // namespace tfb::diag
