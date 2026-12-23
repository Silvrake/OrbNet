@echo off
REM [DEPRECATED] 仅供开发调试使用。正式交付请使用安装包 release\OrbNet-Setup-*.exe（由 build-release.sh 生成）。
chcp 65001 >nul
net session >nul 2>&1
if %errorLevel% neq 0 (
    echo Requesting Administrator privileges for OrbNet Wintun Virtual Adapter...
    powershell -Command "Start-Process -FilePath '%~f0' -Verb RunAs"
    exit /b
)
cd /d "%~dp0\client"
start "" "%~dp0\client\node_modules\electron\dist\electron.exe" .
