# Tiny Flash Browser (Windows & macOS)

一款**超轻量跨平台原生 Flash 浏览器**（macOS 自研核心 **368 KB**，Windows 静态免依赖单体 `TinyFlashBrowser.exe` 仅 **~540 KB**），直接复用系统自带 WebView（Windows `Edge WebView2` / macOS `WKWebView`）运行原版无时间锁 Adobe Flash（64 位 NPAPI），无需打包 150–300 MB 的老版本 Chromium / CEF / Electron。已在 4399 等经典 Flash 页游实机验证可流畅进入并游玩。

> 详细架构设计与“为何如此之小”的拆解，见：[docs/超轻量macOS原生Flash方案说明.md](docs/超轻量macOS原生Flash方案说明.md)

---

## 核心特性

- **极致轻量**：自研二进制体积不足 600 KB（macOS 368 KB / Windows 静态单体 ~540 KB），连同原版无时间锁 Flash 插件整体打包分发仅 **11–12 MB**（对比 CEF 87 / Electron 11 通常 150–300 MB）。
- **双平台原生架构**：
  - **Windows x64**：Win32 + 系统内置 `Edge WebView2` + 原生 64 位 NPAPI 宿主，直接加载 `NPSWF64_*.dll` 硬件窗口渲染，绿色免注册 ActiveX，支持高 DPI 缩放与窗口拖拽自适应；
  - **macOS Apple Silicon (`arm64`)**：原生 `arm64` `WKWebView` + Rosetta 2 微型 `x86_64` NPAPI 宿主 + `CAContext` / `CALayerHost` GPU 跨进程零拷贝合成（内置 CoreGraphics 位图渲染回退模式）。
- **完整页游兼容闭环**：
  - 完整支持 AVM1 / AS3 动画、鼠标、滚轮、键盘、右键菜单与本地 `SharedObject` 存档；
  - 同源及跨域多层 `iframe` 坐标精准对齐、滚动裁剪与 Chromium `<object>` 折叠防裁剪兼容；
  - `NPN_GetURL` / `NPN_PostURL`（含 HTTP 头体拆分）代理、双向 Cookie 同步（Windows `ICoreWebView2CookieManager` + WinHTTP / macOS `WKHTTPCookieStore`）、`window.open` 共享登录弹窗；
  - 标准 `NPObject.hasMethod` + `prompt` 跳板（Trampoline）机制（Windows 同线程 Win32 Fiber / macOS 跨进程跳板），支持任意深度 `JS ⇄ Flash` 同步互调、防死锁，以及 Flash 触发页面跳转时的安全退栈销毁。
- **弹窗避让**：自动响应网页隐藏 Flash 行为及顶层 HTML 登录弹窗遮挡，同时在工具栏提供 **Hide Flash / Show Flash** 一键切换按钮。

---

## 开箱即用下载（推荐）

直接前往 [GitHub Releases](https://github.com/SaltedFish555/tiny-flash-browser/releases) 下载对应平台压缩包（已内置官方无时间锁 Adobe Flash Player `32.0.0.371`）：

| 平台 | 文件 | 说明 |
| :--- | :--- | :--- |
| **Windows x64** | `TinyFlashBrowser-win64-with-flash.zip` | 解压后直接双击 `TinyFlashBrowser.exe`（需要实时终端日志可用同目录 `TinyFlashBrowser_console.exe`） |
| **macOS Apple Silicon (arm64)** | `TinyFlashBrowser-macOS-arm64-with-flash.zip` | 解压后运行 `MacFlashBrowser.app`（首次从 GitHub 下载若提示已损坏，执行 `xattr -cr MacFlashBrowser.app`） |

---

## 快速开始（源码编译与调试）

### Windows 版（`windows` 分支）

- **环境要求**：Windows 10/11 (x64)、系统内置 Edge WebView2 运行时、Visual Studio / Build Tools（勾选「使用 C++ 的桌面开发」）。
- **绿色免注册**：`windows` 分支已内置官方无时间锁 64 位插件 `NPSWF64_32_0_0_371.dll`，也可将任意 64 位 `NPSWF64_*.dll` 放到 `TinyFlashBrowser.exe` 同目录替换，无需 `regsvr32` 注册 ActiveX。
- **一键 Debug 运行（推荐，普通 PowerShell / CMD 即可）**：

```powershell
# 自动查找 VS 编译环境、拉取 WebView2 SDK、增量编译 Debug 并带实时终端日志启动
.\Windows\run.bat "https://www.4399.com/flash/zmhj.htm"
```

- **IDE 一键运行**：
  - **Visual Studio**：直接双击打开 `Windows\TinyFlashBrowser.sln`，点击顶部绿色 **▶ 本地 Windows 调试器（F5）**。
  - **VS Code**：打开仓库根目录后按 `F5` 或 `Ctrl+Shift+B`。
- **Release 静态编译与冒烟测试**：

```powershell
# 生成静态免依赖 TinyFlashBrowser.exe、TinyFlashBrowser_console.exe 与 WinSmokeTest.exe
.\Windows\build.bat

# 启动 Release 版（带日志用 _console，双击无黑框用 TinyFlashBrowser.exe）
.\build\windows\TinyFlashBrowser_console.exe "https://www.4399.com/flash/zmhj.htm?g=3"

# 运行无头真实 NPSWF64 冒烟测试（AVM1 / AS3 / Win32 Fiber Trampoline）
python Tests\generate_test_swf.py
.\build\windows\WinSmokeTest.exe NPSWF64_32_0_0_371.dll
```

### macOS 版（`main` 分支）

- **环境要求**：Apple Silicon (`arm64`) Mac、已安装 **Rosetta 2**、**Xcode Command Line Tools**（`clang`）与 **Python 3**。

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

#### 运行 macOS 内置测试

```bash
# 生成测试用 AVM1 / AS3 SWF 并运行协议级冒烟测试
python3 Tests/generate_test_swf.py && python3 Tests/run_smoke_test.py

# 启动本地综合测试页（需通过 HTTP 访问以完整体验 ExternalInterface）
python3 -m http.server 8080 --directory Tests &
./build/MacFlashBrowser.app/Contents/MacOS/MacFlashBrowser http://127.0.0.1:8080/test_page.html
```

---

## 目录结构

```text
├── HostApp/                  # macOS arm64 主进程：WKWebView、CALayerHost 叠加层、网络流代理、窗口 UI
│   └── Resources/
│       └── flash_shim.js     # 双平台注入脚本：插件伪装、跨 iframe 定位裁剪、ExternalInterface 跳板
├── Helper/                   # macOS x86_64 NPAPI 宿主进程：插件加载、CAContext 导出、事件/流/NPRuntime 桥
│   ├── npapi_headers/        # macOS 64-bit NPAPI / NPRuntime 头文件
│   └── TimeFreezeHook.c      # 可选时间锁绕过钩子（针对 >= 32.0.0.387 带时间锁版本）
├── Shared/                   # macOS 两端共享的 Unix Domain Socket 长度前缀帧传输层
├── Windows/                  # Windows 原生版：Win32 + Edge WebView2 + 原生 64 位 NPAPI + WinHTTP 代理
│   ├── main.cpp              # Win32 窗口、工具栏、输入优先消息循环与命令行入口
│   ├── PluginHost.cpp        # 同线程 + Win32 Fiber 加载 NPSWF64*.dll、owned WS_POPUP 裁剪叠加与防重入销毁
│   ├── NPRuntimeWin.cpp      # NPRuntime 对象桥接与宿主代理生命周期管理
│   ├── WebViewHost.cpp       # 零依赖 WebView2 宿主、跨 iframe 通信、Cookie 同步与登录弹窗
│   ├── NetworkProxy.cpp      # WinHTTP 流式 GET/POST（含 HTTP 头体拆分）与 Cookie 双向同步
│   ├── DebugDiag.h           # 调试诊断（MACFLASH_DEBUG=1 启用看门狗/日志落盘与未处理异常捕获）
│   ├── smoke_test.cpp        # 无头 Windows 真实 NPSWF64 冒烟测试（AVM1 / AS3 / Fiber Trampoline）
│   ├── TinyFlashBrowser.sln  # Visual Studio 一键 F5 调试工程
│   ├── run.bat               # 普通 PowerShell/CMD 一键增量编译并带日志启动 Debug 版
│   └── build.bat             # 自动拉取 WebView2 SDK 并静态编译 Release 单体与冒烟测试
├── scripts/
│   ├── fetch_flash_plugin.py     # macOS：从 Internet Archive 提取 32.0.0.371 Flash Player.plugin
│   └── fetch_flash_plugin_win.py # Windows：纯 Python 从官方安装包 .rsrc 提取 NPSWF64_32_0_0_371.dll
├── Tests/                    # 纯 Python 测试 SWF 生成器、综合测试页与自动化冒烟测试
├── docs/
│   └── 超轻量macOS原生Flash方案说明.md
└── build.sh                  # macOS 一键双架构编译与打包脚本
```

---

## 调试与实用开关

| 环境变量 / 启动参数 | 适用平台 | 说明 |
| :--- | :---: | :--- |
| `MACFLASH_DEBUG=1` | 双平台 | 打印详细网络请求、JS 互调、几何与 NPAPI 日志（Windows 下同时落盘至 `tfb_debug_log.txt`） |
| `MACFLASH_RENDER_MODE=bitmap` | macOS | 切换为 CoreGraphics 离屏绘制回退模式（默认 `calayerhost` GPU 零拷贝） |
| `MACFLASH_FREEZE_EPOCH=1590969600` | macOS | 加载 `>= 32.0.0.387` 带时间锁插件时冻结插件感知时间（`32.0.0.371` 无需设置） |
| `--plugin <path>` | Windows | 指定自定义的 64 位 `NPSWF64_*.dll` 路径 |
| `--console` / `--no-flash` | Windows | 强制弹出控制台窗口 / 禁用 Flash 插件仅启动 WebView2（排查用） |

---

## 已知边界说明

- 由于原生 Flash 叠加层（macOS `CALayerHost` / Windows `WS_POPUP`）位于 WebView 之上，若个别网站弹出非常规 HTML 登录浮层遮挡了交互区域，点击工具栏右上角 **`Hide Flash`** 即可一键露出底层网页弹窗，登录完成后点 **`Show Flash`** 恢复。
- macOS `main` 分支不包含 Adobe 专有二进制文件，请通过 `scripts/fetch_flash_plugin.py` 自行获取或放置合法的 `Flash Player.plugin` 到项目根目录；Windows `windows` 分支及 Release 压缩包已内置官方无时间锁 `NPSWF64_32_0_0_371.dll`，亦可自行替换。
