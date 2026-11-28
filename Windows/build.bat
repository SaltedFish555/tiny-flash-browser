@echo off
setlocal enabledelayedexpansion

set "SCRIPT_DIR=%~dp0"
if "%SCRIPT_DIR:~-1%"=="\" set "SCRIPT_DIR=%SCRIPT_DIR:~0,-1%"
for %%I in ("%SCRIPT_DIR%\..") do set "ROOT_DIR=%%~fI"
set "VENDOR_DIR=%SCRIPT_DIR%\vendor\webview2"
set "OUT_DIR=%ROOT_DIR%\build\windows"

if not exist "%OUT_DIR%" mkdir "%OUT_DIR%"

:: 1. Auto-download official Microsoft.Web.WebView2 NuGet package (headers + static loader lib)
if not exist "%VENDOR_DIR%\build\native\include\WebView2.h" (
    echo == [1/3] Downloading Microsoft.Web.WebView2 NuGet package...
    if not exist "%VENDOR_DIR%" mkdir "%VENDOR_DIR%"
    powershell -NoProfile -Command ^
        "Invoke-WebRequest -Uri 'https://www.nuget.org/api/v2/package/Microsoft.Web.WebView2/1.0.2903.40' -OutFile '%VENDOR_DIR%\wv2.zip'; Expand-Archive -Force '%VENDOR_DIR%\wv2.zip' '%VENDOR_DIR%'; Remove-Item '%VENDOR_DIR%\wv2.zip'"
    if errorlevel 1 (
        echo Failed to download Microsoft.Web.WebView2 NuGet package.
        exit /b 1
    )
)

set "WV2_INC=%VENDOR_DIR%\build\native\include"
set "WV2_LIB=%VENDOR_DIR%\build\native\x64\WebView2LoaderStatic.lib"

if not exist "%WV2_LIB%" (
    echo ERROR: WebView2LoaderStatic.lib not found at %WV2_LIB%
    exit /b 1
)

:: 2. Compile TinyFlashBrowser.exe (single self-contained x64 Win32 + static WebView2 binary)
echo == [2/3] Building TinyFlashBrowser.exe (x64 MSVC)...
cl /nologo /std:c++17 /EHsc /O2 /MT /W3 /wd4068 /DNOMINMAX /DWIN32_LEAN_AND_MEAN /D_CRT_SECURE_NO_WARNINGS /DUNICODE /D_UNICODE ^
    /I"%SCRIPT_DIR%" /I"%WV2_INC%" ^
    "%SCRIPT_DIR%\NPRuntimeWin.cpp" ^
    "%SCRIPT_DIR%\PluginHost.cpp" ^
    "%SCRIPT_DIR%\NetworkProxy.cpp" ^
    "%SCRIPT_DIR%\WebViewHost.cpp" ^
    "%SCRIPT_DIR%\main.cpp" ^
    /Fe:"%OUT_DIR%\TinyFlashBrowser.exe" ^
    /Fo:"%OUT_DIR%\\" ^
    /link /SUBSYSTEM:WINDOWS "%WV2_LIB%" ^
    user32.lib gdi32.lib ole32.lib oleaut32.lib uuid.lib comdlg32.lib shell32.lib shlwapi.lib winhttp.lib advapi32.lib version.lib
if errorlevel 1 exit /b 1

:: 3. Compile WinSmokeTest.exe (headless NPAPI verification binary)
echo == [3/3] Building WinSmokeTest.exe...
cl /nologo /std:c++17 /EHsc /O2 /MT /W3 /wd4068 /DNOMINMAX /DWIN32_LEAN_AND_MEAN /D_CRT_SECURE_NO_WARNINGS /DUNICODE /D_UNICODE ^
    /I"%SCRIPT_DIR%" ^
    "%SCRIPT_DIR%\NPRuntimeWin.cpp" ^
    "%SCRIPT_DIR%\PluginHost.cpp" ^
    "%SCRIPT_DIR%\smoke_test.cpp" ^
    /Fe:"%OUT_DIR%\WinSmokeTest.exe" ^
    /Fo:"%OUT_DIR%\\" ^
    /link /SUBSYSTEM:CONSOLE ^
    user32.lib gdi32.lib ole32.lib shlwapi.lib advapi32.lib
if errorlevel 1 exit /b 1

copy /Y "%ROOT_DIR%\HostApp\Resources\flash_shim.js" "%OUT_DIR%\flash_shim.js" >nul
if exist "%ROOT_DIR%\NPSWF64_32_0_0_371.dll" copy /Y "%ROOT_DIR%\NPSWF64_32_0_0_371.dll" "%OUT_DIR%\NPSWF64_32_0_0_371.dll" >nul
del /Q "%OUT_DIR%\*.obj" >nul 2>&1

echo.
echo == Build complete! Output files:
dir "%OUT_DIR%\TinyFlashBrowser.exe" "%OUT_DIR%\flash_shim.js" "%OUT_DIR%\NPSWF64_32_0_0_371.dll" 2>nul
endlocal
