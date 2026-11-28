@echo off
setlocal

set "SCRIPT_DIR=%~dp0"
if "%SCRIPT_DIR:~-1%"=="\" set "SCRIPT_DIR=%SCRIPT_DIR:~0,-1%"
for %%I in ("%SCRIPT_DIR%\..") do set "ROOT_DIR=%%~fI"

:: 0. Kill stale/hung instances. They share one WebView2 browser process (same user-data folder), and
::    Win32 attaches all their input queues together: one hung old instance freezes mouse/keyboard of every new one.
taskkill /f /im TinyFlashBrowser.exe >nul 2>&1
taskkill /f /im TinyFlashBrowser_console.exe >nul 2>&1

:: 1. Auto-load VS environment if msbuild is not in PATH
where msbuild >nul 2>&1
if errorlevel 1 call :init_vs
where msbuild >nul 2>&1
if errorlevel 1 (
    echo ERROR: Visual Studio MSBuild not found. Install Visual Studio / Build Tools with C++ workload.
    exit /b 1
)

:: 2. Incremental Debug|x64 build (auto-downloads WebView2 SDK on first run, ~1-2s afterwards)
msbuild "%SCRIPT_DIR%\TinyFlashBrowser.sln" /p:Configuration=Debug /p:Platform=x64 /m /nologo /v:minimal
if errorlevel 1 exit /b 1

:: 3. Launch Debug build synchronously in current terminal with verbose logs
set "MACFLASH_DEBUG=1"
"%ROOT_DIR%\build\vs\Debug\TinyFlashBrowser.exe" %*
endlocal
goto :eof

:init_vs
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" goto :eof
for /f "usebackq delims=" %%I in (`"%VSWHERE%" -latest -prerelease -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS_PATH=%%I"
if not defined VS_PATH goto :eof
if exist "%VS_PATH%\VC\Auxiliary\Build\vcvars64.bat" call "%VS_PATH%\VC\Auxiliary\Build\vcvars64.bat" >nul
goto :eof
