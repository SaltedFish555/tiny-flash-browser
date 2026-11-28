# Tiny Flash Browser (macOS)

一款面向 Apple Silicon (`arm64`) macOS 的**超轻量原生浏览器**——自研核心代码仅 **368 KB**，直接基于系统自带的 `WKWebView` 运行原版无时间锁 Adobe Flash（NPAPI v32.0.0.371），无需打包庞大的老版本 Chromium / CEF / Electron。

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
├── scripts/
│   └── fetch_flash_plugin.py # 从 Internet Archive 定向提取并校验 32.0.0.371 插件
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
