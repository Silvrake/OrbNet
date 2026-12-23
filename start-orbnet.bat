@echo off
REM [DEPRECATED] 仅供开发调试使用。正式交付请使用安装包 release\OrbNet-Setup-*.exe（由 build-release.sh 生成）。
chcp 65001 >nul
cd /d "%~dp0\client"
echo Starting OrbNet Windows Desktop Client...
start "" "%~dp0\client\node_modules\electron\dist\electron.exe" .
