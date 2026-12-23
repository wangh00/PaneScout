@echo off
setlocal
cd /d "%~dp0.."
set "VSCMD_START_DIR=%CD%"
if not exist .cache mkdir .cache
set "TEMP=%CD%\.cache"
set "TMP=%TEMP%"
set "DOTNET_CLI_HOME=%TEMP%"
set "VSCMD_SKIP_SENDTELEMETRY=1"
set "VSCMD_SKIP_VCPKG=1"
for /f "usebackq tokens=*" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSROOT=%%i"
if not defined VSROOT (
    echo Install Visual Studio C++ Build Tools and a Windows SDK.
    exit /b 1
)
call "%VSROOT%\Common7\Tools\VsDevCmd.bat" -no_logo -arch=x64 || exit /b 1
chcp 65001 >nul
cmake -S . -B .cache\build -G Ninja -DCMAKE_CXX_COMPILER=cl -DCMAKE_BUILD_TYPE=Release || exit /b 1
cmake --build .cache\build || exit /b 1
cmake --install .cache\build --prefix dist || exit /b 1
call "%~dp0package.cmd"
exit /b %errorlevel%
