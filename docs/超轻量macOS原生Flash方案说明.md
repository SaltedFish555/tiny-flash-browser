# MacFlashBrowser — 368 KB 实现 Apple Silicon macOS 原生运行 Flash

在现代 Apple Silicon (`arm64`) macOS 上，系统原生 `WKWebView` 和主流浏览器早已彻底移除 Flash 支持。传统做法通常是打包一套老版本 **CEF 87 / Electron 11（150–300 MB）**。

**MacFlashBrowser** 采用了一套极简架构：在 **不打包任何浏览器内核、不引入任何第三方依赖** 的前提下，让原生 `WKWebView` 直接运行原版无时间锁 Adobe Flash Player（v32.0.0.371），兼容 AVM1/AS3 页游、跨域 `iframe`、登录弹窗与云存档。

---

## 一、程序有多小？

| 组件 | 体积 | 说明 |
| :--- | :---: | :--- |
| `MacFlashBrowser` (`arm64`) | **184 KB** | 原生主窗口、`WKWebView`、网络代理与叠加层 |
| `MacFlashPluginHost` (`x86_64`) | **148 KB** | 微型 NPAPI 插件宿主进程 |
| `flash_shim.js` | **24 KB** | 网页 DOM 探测、跨 `iframe` 对齐与脚本桥 |
| `libTimeFreezeHook.dylib` | **12 KB** | 可选时间锁绕过钩子（默认不启用） |
| **自研代码合计** | **368 KB** | **不到 0.4 MB** |
| `Flash Player.plugin` (v32.0.0.371) | **28 MB** | 内嵌原版无时间锁插件（LZMA 压缩后约 10 MB） |
| **整包合计 (`MacFlashBrowser.app`)** | **29 MB** | 压缩分发约 **10–12 MB**（对比 CEF/Electron 动辄 150–300 MB） |

---

## 二、为什么能做到这么小？

核心思路只有一句话：**把现代网页交给系统，把历史包袱隔离开，只写最薄的胶水层。**

1. **零内置浏览器内核（省掉 150+ MB）**
   不打包 Chromium / Blink / V8，直接调用 macOS 系统内置的 `WKWebView` 负责现代 HTML/CSS/JS 渲染、HTTPS 证书、登录页和弹窗。
2. **零第三方依赖（自研本体仅 368 KB）**
   主程序与辅助进程全部采用纯 Objective-C，只链接系统自带的 `Cocoa`、`WebKit` 和 `QuartzCore`，编译产出无框架运行时冗余。
3. **选 NPAPI 而非 PPAPI（省掉上万行适配代码）**
   PPAPI 深度耦合 Chromium 内部上百个接口；macOS 原版 NPAPI（`Flash Player.plugin`）只需实现十几个核心 C 回调即可独立驱动，且原生支持输出 CoreAnimation `CALayer`。
4. **复用系统 Rosetta 2 做跨架构隔离（无需打包转译器）**
   Adobe 最终版 Flash 插件只有 `x86_64` 架构，无法被 `arm64` 进程直接 `dlopen`。方案将主程序保持原生 `arm64`，仅把 148 KB 的微型宿主进程编译为 `x86_64`，由 macOS 自带的 Rosetta 2 在后台无感运行。
5. **复用 WindowServer 零拷贝合屏（无需图形转发库）**
   插件产出 `CALayer` 后挂载到远程 `CAContext` 并导出一个整型 `contextId`；主进程在 `WKWebView` 对应坐标放置原生 `CALayerHost` 绑定同一个 `contextId`，画面直接由系统 WindowServer 在 GPU 显存里跨进程合成，零像素拷贝、无视频编解码依赖。

---

## 三、整体架构速览

```mermaid
flowchart LR
    subgraph App["arm64 主进程 (184 KB)"]
        WV["WKWebView + flash_shim.js<br/>探测 SWF / 跨 iframe 坐标 / 弹窗避让"]
        OV["CALayerHost 叠加层<br/>GPU 零拷贝显示 + 鼠键事件捕获"]
        NET["NetworkStreamProxy<br/>NSURLSession + Cookie 双向同步"]
    end

    subgraph Helper["x86_64 宿主进程 via Rosetta 2 (148 KB)"]
        NP["NPAPI 0.27 宿主<br/>Timer / Stream / NPRuntime"]
        FP["Flash Player.plugin (32.0.0.371)<br/>CALayer -> CAContext"]
    end

    WV <-->|"Unix Socket + prompt 同步跳板"| NP
    OV <-->|"NPCocoaEvent 输入事件"| NP
    NET <-->|"GET/POST 流与 Cookie"| NP
    FP -.->|"WindowServer 零拷贝合屏 (contextId)"| OV
```

关键兼容机制一览：
- **网页 JS ⇄ Flash 同步互调**：通过 `NPObject.hasMethod` 按需暴露真实回调方法（不干扰 jQuery/React/Vue），利用 `WKUIDelegate` 拦截专用 `window.prompt()` 做**跳板循环（Trampoline）**，避免 `JS → Flash → JS → Flash` 嵌套调用死锁。
- **网络与登录存档**：自动拆分 NPAPI `NPN_PostURL` 的原始 HTTP 请求头与正文，与 `WKHTTPCookieStore` 双向同步 Cookie，并支持 `window.open` 共享会话弹窗。
- **跨 `iframe` 与弹窗避让**：自动累加多层同源/跨域 `iframe` 坐标与滚动裁剪框；当网页隐藏 Flash 或弹出 HTML 登录框时自动避让（顶部亦提供 **Hide Flash** 手动切换按钮）。

---

## 四、快速构建与运行

```bash
# 1. 拉取并校验官方无时间锁 Flash Player.plugin (32.0.0.371，约 13 MB)
python3 scripts/fetch_flash_plugin.py

# 2. 一键编译 arm64 主程序 + x86_64 宿主并打包为 .app（约 2 秒）
./build.sh

# 3. 运行自动化冒烟测试（验证 AVM1/AS3 渲染、鼠键、GetURL、ExternalInterface 跳板）
python3 Tests/generate_test_swf.py && python3 Tests/run_smoke_test.py

# 4. 启动并打开在线 Flash 网页或本地 .swf 文件
./build/MacFlashBrowser.app/Contents/MacOS/MacFlashBrowser "https://www.4399.com/flash/zmhj.htm?g=3"
```
