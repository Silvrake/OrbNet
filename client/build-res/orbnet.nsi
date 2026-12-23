; OrbNet Windows installer (built on Linux with system makensis by build-release.sh)
; Inputs (passed via -D):  APP_VERSION, SRC_DIR (release/app: OrbNet.exe Go+WebView2 shell, orbnetd, wintun, mihomo), OUT_FILE, ICON_FILE
Unicode true
ManifestDPIAware true
SetCompressor /SOLID lzma

!ifndef APP_VERSION
  !define APP_VERSION "2.2.0"
!endif
!define APP_NAME      "OrbNet"
!define APP_EXE       "OrbNet.exe"
!define APP_ID        "com.orbnet.client"
!define UNINST_KEY    "Software\Microsoft\Windows\CurrentVersion\Uninstall\${APP_ID}"

Name "${APP_NAME} ${APP_VERSION} Test"
OutFile "${OUT_FILE}"
InstallDir "$PROGRAMFILES64\${APP_NAME}"
InstallDirRegKey HKLM "Software\${APP_NAME}" "InstallDir"
RequestExecutionLevel admin
BrandingText "${APP_NAME} ${APP_VERSION}"

VIProductVersion "${APP_VERSION}.0"
VIAddVersionKey /LANG=2052 "ProductName" "${APP_NAME}"
VIAddVersionKey /LANG=2052 "FileDescription" "${APP_NAME} Test Setup"
VIAddVersionKey /LANG=2052 "FileVersion" "${APP_VERSION}"
VIAddVersionKey /LANG=2052 "ProductVersion" "${APP_VERSION}"
VIAddVersionKey /LANG=2052 "LegalCopyright" "${APP_NAME}"

!include "MUI2.nsh"
!include "x64.nsh"
!include "LogicLib.nsh"

!define MUI_ICON   "${ICON_FILE}"
!define MUI_UNICON "${ICON_FILE}"
!define MUI_ABORTWARNING
!define MUI_FINISHPAGE_RUN "$INSTDIR\${APP_EXE}"
!define MUI_FINISHPAGE_RUN_TEXT "$(OrbLaunch)"

!insertmacro MUI_PAGE_WELCOME
!insertmacro MUI_PAGE_DIRECTORY
!insertmacro MUI_PAGE_COMPONENTS
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_PAGE_FINISH
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES
!insertmacro MUI_LANGUAGE "SimpChinese"
!insertmacro MUI_LANGUAGE "English"
LangString OrbLaunch ${LANG_SIMPCHINESE} "启动 ${APP_NAME}"
LangString OrbLaunch ${LANG_ENGLISH} "Start ${APP_NAME}"
LangString OrbX64 ${LANG_SIMPCHINESE} "${APP_NAME} 仅支持 64 位 Windows。"
LangString OrbX64 ${LANG_ENGLISH} "${APP_NAME} requires 64-bit Windows."
LangString OrbMain ${LANG_SIMPCHINESE} "!${APP_NAME} 主程序"
LangString OrbMain ${LANG_ENGLISH} "!${APP_NAME} application"
LangString OrbDesktop ${LANG_SIMPCHINESE} "桌面快捷方式"
LangString OrbDesktop ${LANG_ENGLISH} "Desktop shortcut"
LangString OrbAuto ${LANG_SIMPCHINESE} "开机自动启动"
LangString OrbAuto ${LANG_ENGLISH} "Start at sign-in"
LangString OrbCoreDesc ${LANG_SIMPCHINESE} "OrbNet 桌面客户端 (WebView2)、orbnetd 组网守护进程、Wintun 驱动与 Mihomo 内核"
LangString OrbCoreDesc ${LANG_ENGLISH} "OrbNet desktop client (WebView2), orbnetd, Wintun and Mihomo"
LangString OrbShortcutDesc ${LANG_SIMPCHINESE} "在桌面创建快捷方式"
LangString OrbShortcutDesc ${LANG_ENGLISH} "Create a desktop shortcut"
LangString OrbAutoDesc ${LANG_SIMPCHINESE} "登录 Windows 时以管理员权限自动启动 OrbNet"
LangString OrbAutoDesc ${LANG_ENGLISH} "Start OrbNet as administrator at sign-in"
LangString OrbRemove ${LANG_SIMPCHINESE} "卸载 ${APP_NAME}"
LangString OrbRemove ${LANG_ENGLISH} "Uninstall ${APP_NAME}"


!macro KillOrbNet
  ; Stop UI, daemon and Clash core so files in $INSTDIR are not locked
  nsExec::Exec 'taskkill /F /T /IM ${APP_EXE}'
  Pop $0
  nsExec::Exec 'taskkill /F /T /IM orbnetd.exe'
  Pop $0
  nsExec::Exec 'taskkill /F /T /IM clash-core.exe'
  Pop $0
  Sleep 800
!macroend

Function .onInit
  !insertmacro MUI_LANGDLL_DISPLAY
  ${IfNot} ${RunningX64}
    MessageBox MB_ICONSTOP "$(OrbX64)"
    Abort
  ${EndIf}
  SetRegView 64
FunctionEnd

Function un.onInit
  SetRegView 64
FunctionEnd

Section "$(OrbMain)" SecMain
  SectionIn RO
  !insertmacro KillOrbNet
  SetOutPath "$INSTDIR"
  ; Remove leftovers of the old Electron-based build (keeps user data in %APPDATA%)
  RMDir /r "$INSTDIR\resources"
  RMDir /r "$INSTDIR\locales"
  Delete "$INSTDIR\*.pak"
  Delete "$INSTDIR\*.dat"
  Delete "$INSTDIR\*.bin"
  Delete "$INSTDIR\LICENSE*"
  Delete "$INSTDIR\d3dcompiler_47.dll"
  Delete "$INSTDIR\ffmpeg.dll"
  Delete "$INSTDIR\libEGL.dll"
  Delete "$INSTDIR\libGLESv2.dll"
  Delete "$INSTDIR\vk_swiftshader*"
  Delete "$INSTDIR\vulkan-1.dll"
  File /r "${SRC_DIR}\*.*"

  WriteUninstaller "$INSTDIR\Uninstall ${APP_NAME}.exe"
  WriteRegStr HKLM "Software\${APP_NAME}" "InstallDir" "$INSTDIR"

  ; Add/Remove Programs entry
  WriteRegStr   HKLM "${UNINST_KEY}" "DisplayName" "${APP_NAME}"
  WriteRegStr   HKLM "${UNINST_KEY}" "DisplayVersion" "${APP_VERSION}"
  WriteRegStr   HKLM "${UNINST_KEY}" "Publisher" "${APP_NAME}"
  WriteRegStr   HKLM "${UNINST_KEY}" "DisplayIcon" "$INSTDIR\${APP_EXE},0"
  WriteRegStr   HKLM "${UNINST_KEY}" "InstallLocation" "$INSTDIR"
  WriteRegStr   HKLM "${UNINST_KEY}" "UninstallString" '"$INSTDIR\Uninstall ${APP_NAME}.exe"'
  WriteRegStr   HKLM "${UNINST_KEY}" "QuietUninstallString" '"$INSTDIR\Uninstall ${APP_NAME}.exe" /S'
  WriteRegDWORD HKLM "${UNINST_KEY}" "NoModify" 1
  WriteRegDWORD HKLM "${UNINST_KEY}" "NoRepair" 1

  ; orbnet:// deep link protocol
  WriteRegStr HKCR "orbnet" "" "URL:OrbNet Deep Link"
  WriteRegStr HKCR "orbnet" "URL Protocol" ""
  WriteRegStr HKCR "orbnet\DefaultIcon" "" "$INSTDIR\${APP_EXE},0"
  WriteRegStr HKCR "orbnet\shell\open\command" "" '"$INSTDIR\${APP_EXE}" "%1"'

  ; Start menu
  SetShellVarContext all
  CreateDirectory "$SMPROGRAMS\${APP_NAME}"
  CreateShortCut "$SMPROGRAMS\${APP_NAME}\${APP_NAME}.lnk" "$INSTDIR\${APP_EXE}" "" "$INSTDIR\${APP_EXE}" 0
  CreateShortCut "$SMPROGRAMS\${APP_NAME}\$(OrbRemove).lnk" "$INSTDIR\Uninstall ${APP_NAME}.exe"
SectionEnd

Section "$(OrbDesktop)" SecDesktop
  SetShellVarContext all
  CreateShortCut "$DESKTOP\${APP_NAME}.lnk" "$INSTDIR\${APP_EXE}" "" "$INSTDIR\${APP_EXE}" 0
SectionEnd

Section /o "$(OrbAuto)" SecAutostart
  ; App requires admin (Wintun), so use a highest-privilege logon task instead of the Run key
  nsExec::Exec 'schtasks /Create /F /RL HIGHEST /SC ONLOGON /TN "${APP_NAME} Autostart" /TR "\"$INSTDIR\${APP_EXE}\""'
  Pop $0
SectionEnd

!insertmacro MUI_FUNCTION_DESCRIPTION_BEGIN
  !insertmacro MUI_DESCRIPTION_TEXT ${SecMain} "$(OrbCoreDesc)"
  !insertmacro MUI_DESCRIPTION_TEXT ${SecDesktop} "$(OrbShortcutDesc)"
  !insertmacro MUI_DESCRIPTION_TEXT ${SecAutostart} "$(OrbAutoDesc)"
!insertmacro MUI_FUNCTION_DESCRIPTION_END

Section "Uninstall"
  !insertmacro KillOrbNet
  nsExec::Exec 'schtasks /Delete /F /TN "${APP_NAME} Autostart"'
  Pop $0
  ; Remove firewall rules added by orbnetd
  nsExec::Exec 'netsh advfirewall firewall delete rule name="OrbNet Virtual Mesh ICMP"'
  Pop $0

  SetShellVarContext all
  Delete "$DESKTOP\${APP_NAME}.lnk"
  RMDir /r "$SMPROGRAMS\${APP_NAME}"

  DeleteRegKey HKCR "orbnet"
  DeleteRegKey HKLM "${UNINST_KEY}"
  DeleteRegKey HKLM "Software\${APP_NAME}"

  RMDir /r "$INSTDIR"
  ; User data (%APPDATA%\orbnet-windows-client\mesh_data: keys, network state, Clash profiles) is kept on purpose.
SectionEnd
