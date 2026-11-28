#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "$0")" && pwd)"
BUILD_DIR="$ROOT_DIR/build"
APP_DIR="$BUILD_DIR/MacFlashBrowser.app"

mkdir -p \
  "$APP_DIR/Contents/MacOS" \
  "$APP_DIR/Contents/Helpers" \
  "$APP_DIR/Contents/Resources" \
  "$APP_DIR/Contents/PlugIns"

echo "== [1/4] Building x86_64 Helper (MacFlashPluginHost) + optional TimeFreezeHook..."
clang -arch x86_64 -fobjc-arc -g -O2 -Wall -Wno-deprecated-declarations \
  -I"$ROOT_DIR/Shared" -I"$ROOT_DIR/Helper" \
  "$ROOT_DIR/Shared/IPCTransport.m" \
  "$ROOT_DIR/Helper/PluginLoader.m" \
  "$ROOT_DIR/Helper/PluginInstance.m" \
  "$ROOT_DIR/Helper/InputEventBridge.m" \
  "$ROOT_DIR/Helper/StreamManager.m" \
  "$ROOT_DIR/Helper/NPRuntimeBridge.m" \
  "$ROOT_DIR/Helper/main.m" \
  -framework Cocoa -framework QuartzCore \
  -o "$APP_DIR/Contents/Helpers/MacFlashPluginHost"

clang -arch x86_64 -dynamiclib -O2 \
  "$ROOT_DIR/Helper/TimeFreezeHook.c" \
  -framework CoreFoundation \
  -o "$APP_DIR/Contents/Helpers/libTimeFreezeHook.dylib"

echo "== [2/4] Building arm64 HostApp (MacFlashBrowser)..."
clang -arch arm64 -fobjc-arc -O2 -Wall -Wno-deprecated-declarations \
  -I"$ROOT_DIR/Shared" -I"$ROOT_DIR/HostApp" \
  "$ROOT_DIR/Shared/IPCTransport.m" \
  "$ROOT_DIR/HostApp/HelperProcessManager.m" \
  "$ROOT_DIR/HostApp/NetworkStreamProxy.m" \
  "$ROOT_DIR/HostApp/FlashOverlayManager.m" \
  "$ROOT_DIR/HostApp/FlashWebViewController.m" \
  "$ROOT_DIR/HostApp/AppDelegate.m" \
  "$ROOT_DIR/HostApp/main.m" \
  -framework Cocoa -framework WebKit -framework QuartzCore \
  -o "$APP_DIR/Contents/MacOS/MacFlashBrowser"

echo "== [3/4] Assembling MacFlashBrowser.app bundle..."
cat > "$APP_DIR/Contents/Info.plist" <<'PLIST'
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
  <key>CFBundleDevelopmentRegion</key><string>en</string>
  <key>CFBundleExecutable</key><string>MacFlashBrowser</string>
  <key>CFBundleIdentifier</key><string>com.local.MacFlashBrowser</string>
  <key>CFBundleName</key><string>MacFlashBrowser</string>
  <key>CFBundlePackageType</key><string>APPL</string>
  <key>CFBundleShortVersionString</key><string>1.0</string>
  <key>CFBundleVersion</key><string>1</string>
  <key>NSHighResolutionCapable</key><true/>
  <key>NSAppTransportSecurity</key>
  <dict>
    <key>NSAllowsArbitraryLoads</key><true/>
  </dict>
</dict>
</plist>
PLIST

cp "$ROOT_DIR/HostApp/Resources/flash_shim.js" "$APP_DIR/Contents/Resources/"
if [ -d "$ROOT_DIR/Flash Player.plugin" ] && [ ! -d "$APP_DIR/Contents/PlugIns/Flash Player.plugin" ]; then
  cp -a "$ROOT_DIR/Flash Player.plugin" "$APP_DIR/Contents/PlugIns/Flash Player.plugin"
fi

echo "== [4/4] Ad-hoc signing (without hardened library validation so Helper can dlopen Adobe plugin)..."
codesign --force --sign - "$APP_DIR/Contents/Helpers/libTimeFreezeHook.dylib"
codesign --force --sign - "$APP_DIR/Contents/Helpers/MacFlashPluginHost"
codesign --force --sign - "$APP_DIR/Contents/MacOS/MacFlashBrowser"

echo "== Architectures:"
lipo -info "$APP_DIR/Contents/MacOS/MacFlashBrowser"
lipo -info "$APP_DIR/Contents/Helpers/MacFlashPluginHost"
echo "Build complete: $APP_DIR"
