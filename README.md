# Tiny Flash Browser (macOS & Windows)

一款**超轻量原生浏览器**（macOS 自研核心 **368 KB**，Windows 静态免依赖单体 `TinyFlashBrowser.exe` 仅 **534 KB** / 压缩包 **268 KB**），直接复用系统自带 WebView（macOS `WKWebView` / Windows `Edge WebView2`）运行原版无时间锁 Adobe Flash（NPAPI），无需打包 150–300 MB 的老版本 Chromium / CEF / Electron。

> 详细架构设计与“为何如此之小”的拆解，见：[docs/超轻量macOS原生Flash方案说明.md](docs/超轻量macOS原生Flash方案说明.md)

---

## 核心特性

- **极致轻量**：自研二进制与脚本合计仅 **368 KB**（主程序 `arm64` 184 KB + 插件宿主 `x86_64` 148 KB + 注入脚本 24 KB + 可选时间锁钩子 12 KB），打包压缩分发仅约 **10–12 MB**（对比 CEF 87 / Electron 11 通常 150–300 MB）。
- **跨架构原生运行**：主程序原生 `arm64` 运行系统 `WKWebView`，后台通过 macOS Rosetta 2 无感拉起微型 `x86_64` 宿主进程加载原版 `Flash Player.plugin`。
- **GPU 跨进程零拷贝合成**：基于 `CAContext` + `CALayerHost` 由 WindowServer 直接合屏，同时内置 CoreGraphics 位图渲染回退模式（`MACFLASH_RENDER_MODE=bitmap`）。
- **完整页游兼容闭环**：
  - 完整支持 AVM1 / AS3 动画、鼠标、滚轮、键盘、右键菜单与本地 `SharedObject` 存档；
  - 同源及跨域多层 `iframe` 坐标精准对齐与滚动裁剪；
  - `NPN_GetURL` / `NPN_PostURL`（含 HTTP 头体拆分）代理、`WKHTTPCookieStore` 双向 Cookie 同步、`window.open` 共享登录弹窗；
  - 浏览器标准 `NPObject.hasMethod` + `prompt` 跳板（Trampoline）机制，支持任意深度 `JS ⇄ Flash` 同步互调且不死锁、不干扰 jQuery/React/Vue。
- **弹窗避让**：自动响应网页隐藏 Flash 行为及顶层 HTML 登录弹窗遮挡，同时在工具栏提供 **Hide Flash / Show Flash** 一键切换按钮。

---

## 环境要求

- Apple Silicon (`arm64`) Mac，已安装 **Rosetta 2** 与 **Xcode Command Line Tools**（`clang`）
- Python 3（用于拉取官方无时间锁插件及运行测试）

---

## 快速开始

```bash
# 1. 克隆仓库
git clone https://github.com/SaltedFish555/tiny-flash-browser.git
cd tiny-flash-browser

# 2. 拉取并校验官方无时间锁 Adobe Flash Player 32.0.0.371 (仅下载 ~13 MB)
python3 scripts/fetch_flash_plugin.py

# 3. 一键编译 arm64 主程序 + x86_64 宿主并打包 .app (约 2 秒)
./build.sh

# 4. 打开在线 Flash 网页或本地 .swf 文件
./build/MacFlashBrowser.app/Contents/MacOS/MacFlashBrowser "https://www.4399.com/flash/zmhj.htm?g=3"
# 或直接打开本地 SWF：
./build/MacFlashBrowser.app/Contents/MacOS/MacFlashBrowser /path/to/game.swf
```

### 运行内置测试

```bash
# 生成测试用 AVM1 / AS3 SWF 并运行协议级冒烟测试
python3 Tests/generate_test_swf.py && python3 Tests/run_smoke_test.py

# 启动本地综合测试页（需通过 HTTP 访问以完整体验 ExternalInterface）
python3 -m http.server 8080 --directory Tests &
./build/MacFlashBrowser.app/Contents/MacOS/MacFlashBrowser http://127.0.0.1:8080/test_page.html
```

### Windows 版快速开始（`windows` 分支）

- **最省事（无需编译）**：直接从 [Releases](https://github.com/SaltedFish555/tiny-flash-browser/releases) 下载 `TinyFlashBrowser-win64-with-flash.zip`，解压后双击 `TinyFlashBrowser.exe` 即可运行。
- **源码编译环境**：Windows 10/11 (x64)、已内置 Edge WebView2 运行时、Visual Studio / Build Tools（勾选「使用 C++ 的桌面开发」）。
- **绿色免注册**：`windows` 分支已内置官方无时间锁 64 位插件 `NPSWF64_32_0_0_371.dll`，也支持把任意 64 位 `NPSWF64_*.dll` 放到 `TinyFlashBrowser.exe` 同目录替换，无需 `regsvr32` 注册 ActiveX。

- **Visual Studio 一键运行（带实时终端日志与断点调试）**：直接双击打开 `Windows\TinyFlashBrowser.sln`，点顶部绿色 **▶ 本地 Windows 调试器（F5）** 即可自动拉取 WebView2 SDK、编译并带控制台窗口启动。
- **VS Code 一键运行**：打开仓库目录后按 `F5` 或 `Ctrl+Shift+B` 即可自动编译并在内置终端实时运行。
- **命令行编译运行**：

```powershell
# 1. 直接在普通 PowerShell / CMD 下运行（自动查找本机 VS 编译环境并拉取 WebView2 SDK）
.\Windows\build.bat

# 2. 运行（TinyFlashBrowser_console.exe 会在终端实时输出日志；或双击 TinyFlashBrowser.exe）
.\build\windows\TinyFlashBrowser_console.exe "https://www.4399.com/flash/zmhj.htm?g=3"
```

---

## 目录结构

```text
├── HostApp/                  # arm64 主进程：WKWebView、CALayerHost 叠加层、网络流代理、窗口 UI
│   └── Resources/
│       └── flash_shim.js     # 注入脚本：插件伪装、跨 iframe 定位裁剪、ExternalInterface 跳板
├── Helper/                   # x86_64 NPAPI 宿主进程：插件加载、CAContext 导出、事件/流/NPRuntime 桥
│   ├── npapi_headers/        # macOS 64-bit NPAPI / NPRuntime 头文件
│   └── TimeFreezeHook.c      # 可选时间锁绕过钩子（针对 >= 32.0.0.387 带时间锁版本）
├── Shared/                   # 两端共享的 Unix Domain Socket 长度前缀帧传输层
├── Windows/                  # Windows 原生版：Win32 + Edge WebView2 + 原生 64 位 NPAPI + WinHTTP 代理
│   ├── PluginHost.cpp        # 独立 STA 线程加载 NPSWF64*.dll、HWND 裁剪叠加窗口与跳板桥
│   ├── WebViewHost.cpp       # 零依赖 WebView2 宿主、跨 iframe 通信、Cookie 同步与登录弹窗
│   ├── NetworkProxy.cpp      # WinHTTP 流式 GET/POST（含 HTTP 头体拆分）与 Cookie 双向同步
│   ├── smoke_test.cpp        # 无头 Windows 真实 NPSWF64 冒烟测试（AVM1 / AS3 / Trampoline）
│   └── build.bat             # 自动拉取 WebView2 SDK 并静态编译单体 TinyFlashBrowser.exe
├── scripts/
│   ├── fetch_flash_plugin.py     # macOS：从 Internet Archive 提取 32.0.0.371 Flash Player.plugin
│   └── fetch_flash_plugin_win.py # Windows：纯 Python 从官方安装包 .rsrc 提取 NPSWF64_32_0_0_371.dll
├── Tests/                    # 纯 Python 测试 SWF 生成器、综合测试页与自动化冒烟测试
├── docs/
│   └── 超轻量macOS原生Flash方案说明.md
└── build.sh                  # 一键双架构编译与打包脚本
```

---

## 调试与实用开关

| 环境变量 | 说明 |
| :--- | :--- |
| `MACFLASH_DEBUG=1` | 打印详细网络请求（`[Host][NET]`）、JS 互调（`[Host][JSEVAL]`）与 NPAPI 日志 |
| `MACFLASH_RENDER_MODE=bitmap` | 切换为 CoreGraphics 离屏绘制回退模式（默认 `calayerhost` GPU 零拷贝） |
| `MACFLASH_FREEZE_EPOCH=1590969600` | 加载 `>= 32.0.0.387` 带时间锁插件时冻结插件感知时间（`32.0.0.371` 无需设置） |

---

## 已知边界说明

- 由于原生 `CALayerHost` 叠加层位于 `WKWebView` 之上，若个别网站弹出非常规 HTML 登录浮层遮挡了交互区域，点击工具栏右上角 **`Hide Flash`** 即可一键露出底层网页弹窗，登录完成后点 **`Show Flash`** 恢复。
- 本仓库不包含 Adobe 专有二进制文件，请通过 `scripts/fetch_flash_plugin.py` 自行获取或放置合法的 `Flash Player.plugin` 到项目根目录。
