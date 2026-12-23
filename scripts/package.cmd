@echo off
setlocal
cd /d "%~dp0.."
if not exist .cache mkdir .cache
set "TEMP=%CD%\.cache"
set "TMP=%TEMP%"
powershell.exe -NoProfile -NonInteractive -Command "$ErrorActionPreference='Stop'; $exe=Get-Item -LiteralPath 'dist\PaneScout.exe'; $zip='dist\PaneScout-v'+$exe.VersionInfo.ProductVersion+'-win-x64.zip'; Compress-Archive -LiteralPath $exe.FullName,'LICENSE' -DestinationPath $zip -Force; Write-Output $zip"
exit /b %errorlevel%
