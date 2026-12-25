@echo off
setlocal
cd /d "%~dp0.."
set "BUILD_DIR=.cache\build"
rem MSVC's CMake compiler probe can abort in a non-ASCII source directory.
powershell.exe -NoProfile -NonInteractive -Command "if ($PWD.Path -match '[^\x00-\x7f]') { exit 1 }" && goto build
for %%D in (W V U T S R Q P O N M L K J I H G F) do if not exist %%D:\ (
    subst %%D: "%CD%" && (
        set "BUILD_DIR=.cache\%%Dbuild"
        pushd %%D:\
        call :build
        if errorlevel 1 goto failed
        popd
        subst %%D: /d
        exit /b 0
    )
)
goto build
:failed
set "BUILD_DRIVE=%CD:~0,2%"
popd
subst %BUILD_DRIVE% /d
exit /b 1

:build
echo Building Wclar in "%CD%\%BUILD_DIR%"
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
cmake --version || exit /b 1
cmake -S . -B "%BUILD_DIR%" -G Ninja -DCMAKE_C_COMPILER=cl -DCMAKE_CXX_COMPILER=cl -DCMAKE_BUILD_TYPE=Release || exit /b 1
cmake --build "%BUILD_DIR%" || exit /b 1
cmake --install "%BUILD_DIR%" --prefix dist || exit /b 1
exit /b 0
