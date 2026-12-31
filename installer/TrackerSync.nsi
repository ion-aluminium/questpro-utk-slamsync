; TrackerSync Windows Application Installer (NSIS MUI2)
; Produces a complete standalone Windows app installer with custom icon,
; multi-language UI (EN/ZH/JA/KO), Start Menu & Desktop shortcuts,
; Windows Settings -> Apps uninstall entry, and SteamVR registration.

Unicode true
SetCompressor /SOLID lzma

!define APP_NAME "TrackerSync"
!define APP_DISPLAY_NAME "TrackerSync (Quest Pro & VUT SLAM Sync)"
!define APP_PUBLISHER "TrackerSync Contributors"
!define APP_URL "https://github.com/ion-aluminium/questpro-utk-slamsync"
!define APP_EXE "TrackerSync.exe"
!define APP_UNINST_KEY "Software\Microsoft\Windows\CurrentVersion\Uninstall\TrackerSync"

!ifndef APP_VERSION
  !define APP_VERSION "0.1.0-alpha"
!endif
!ifndef PAYLOAD_DIR
  !define PAYLOAD_DIR "..\dist"
!endif
!ifndef OUT_FILE
  !define OUT_FILE "..\dist\TrackerSync-v${APP_VERSION}-Setup.exe"
!endif

Name "${APP_NAME} ${APP_VERSION}"
OutFile "${OUT_FILE}"
InstallDir "$LOCALAPPDATA\Programs\TrackerSync"
InstallDirRegKey HKCU "${APP_UNINST_KEY}" "InstallLocation"
RequestExecutionLevel user
ShowInstDetails show
ShowUnInstDetails show

; Embed installer & uninstaller icon + version info
!include "MUI2.nsh"
!include "FileFunc.nsh"
!include "LogicLib.nsh"

!define MUI_ICON "..\assets\trackersync.ico"
!define MUI_UNICON "..\assets\trackersync.ico"
!define MUI_ABORTWARNING
!define MUI_FINISHPAGE_RUN "$INSTDIR\${APP_EXE}"
!define MUI_FINISHPAGE_RUN_TEXT "$(STR_LAUNCH_APP)"
!define MUI_FINISHPAGE_LINK "${APP_URL}"
!define MUI_FINISHPAGE_LINK_LOCATION "${APP_URL}"

; Installer pages
!insertmacro MUI_PAGE_WELCOME
!insertmacro MUI_PAGE_LICENSE "..\LICENSE"
!insertmacro MUI_PAGE_COMPONENTS
!insertmacro MUI_PAGE_DIRECTORY
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_PAGE_FINISH

; Uninstaller pages
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES

; Multi-language installer support (auto-selects OS UI language, fallback English)
!insertmacro MUI_LANGUAGE "English"
!insertmacro MUI_LANGUAGE "SimpChinese"
!insertmacro MUI_LANGUAGE "Japanese"
!insertmacro MUI_LANGUAGE "Korean"

; Localized component & finish strings
LangString STR_SEC_CORE ${LANG_ENGLISH} "TrackerSync Core Application (Required)"
LangString STR_SEC_CORE ${LANG_SIMPCHINESE} "TrackerSync 主程序（必选）"
LangString STR_SEC_CORE ${LANG_JAPANESE} "TrackerSync 本体（必須）"
LangString STR_SEC_CORE ${LANG_KOREAN} "TrackerSync 기본 앱 (필수)"

LangString STR_SEC_OVERLAY ${LANG_ENGLISH} "Register SteamVR Dashboard Overlay"
LangString STR_SEC_OVERLAY ${LANG_SIMPCHINESE} "注册 SteamVR 头显内覆盖面板"
LangString STR_SEC_OVERLAY ${LANG_JAPANESE} "SteamVR ダッシュボードオーバーレイを登録"
LangString STR_SEC_OVERLAY ${LANG_KOREAN} "SteamVR 대시보드 오버레이 등록"

LangString STR_SEC_DRIVER ${LANG_ENGLISH} "Register Built-in Native VUT Driver (Zero-SpaceCal)"
LangString STR_SEC_DRIVER ${LANG_SIMPCHINESE} "注册内置原生追踪器驱动（免 SpaceCal）"
LangString STR_SEC_DRIVER ${LANG_JAPANESE} "内蔵ネイティブ VUT ドライバを登録"
LangString STR_SEC_DRIVER ${LANG_KOREAN} "내장 네이티브 VUT 드라이버 등록"

LangString STR_SEC_SHORTCUTS ${LANG_ENGLISH} "Desktop & Start Menu Shortcuts"
LangString STR_SEC_SHORTCUTS ${LANG_SIMPCHINESE} "创建桌面与开始菜单快捷方式"
LangString STR_SEC_SHORTCUTS ${LANG_JAPANESE} "デスクトップとスタートメニューのショートカット"
LangString STR_SEC_SHORTCUTS ${LANG_KOREAN} "바탕 화면 및 시작 메뉴 바로 가기"

LangString STR_DESC_CORE ${LANG_ENGLISH} "Installs TrackerSync.exe, OpenVR runtime, Quest Pro companion APK, and icons."
LangString STR_DESC_CORE ${LANG_SIMPCHINESE} "安装 TrackerSync 主程序、OpenVR 运行库、Quest Pro 伴侣 APK 与图标资源。"
LangString STR_DESC_CORE ${LANG_JAPANESE} "TrackerSync 本体、OpenVR ランタイム、Quest Pro コンパニオン APK をインストールします。"
LangString STR_DESC_CORE ${LANG_KOREAN} "TrackerSync 본체, OpenVR 런타임, Quest Pro 컴패니언 APK를 설치합니다."

LangString STR_DESC_OVERLAY ${LANG_ENGLISH} "Adds TrackerSync to the SteamVR dashboard so you can align right inside your headset."
LangString STR_DESC_OVERLAY ${LANG_SIMPCHINESE} "将 TrackerSync 注册到 SteamVR 面板，可在头显内直接查看与一键对齐。"
LangString STR_DESC_OVERLAY ${LANG_JAPANESE} "SteamVR ダッシュボードに TrackerSync を登録し、HMD 内から直接操作できます。"
LangString STR_DESC_OVERLAY ${LANG_KOREAN} "SteamVR 대시보드에 TrackerSync를 등록하여 헤드셋 안에서 바로 정렬합니다."

LangString STR_DESC_DRIVER ${LANG_ENGLISH} "Optional built-in MIT OpenVR driver for direct VUT alignment without installing SpaceCalibrator."
LangString STR_DESC_DRIVER ${LANG_SIMPCHINESE} "可选：注册内置 MIT 原生 OpenVR 驱动，无需额外安装 SpaceCalibrator。"
LangString STR_DESC_DRIVER ${LANG_JAPANESE} "オプション：SpaceCalibrator なしで直接アラインメントできる内蔵 MIT ドライバを登録します。"
LangString STR_DESC_DRIVER ${LANG_KOREAN} "선택 사항: SpaceCalibrator 없이 직접 정렬하는 내장 MIT 드라이버를 등록합니다."

LangString STR_DESC_SHORTCUTS ${LANG_ENGLISH} "Creates Desktop and Start Menu shortcuts with the TrackerSync application icon."
LangString STR_DESC_SHORTCUTS ${LANG_SIMPCHINESE} "在桌面与开始菜单创建带 TrackerSync 应用图标的快捷方式。"
LangString STR_DESC_SHORTCUTS ${LANG_JAPANESE} "デスクトップとスタートメニューに TrackerSync アイコン付きショートカットを作成します。"
LangString STR_DESC_SHORTCUTS ${LANG_KOREAN} "바탕 화면과 시작 메뉴에 TrackerSync 아이콘 바로 가기를 만듭니다."

LangString STR_LAUNCH_APP ${LANG_ENGLISH} "Launch TrackerSync now"
LangString STR_LAUNCH_APP ${LANG_SIMPCHINESE} "立即启动 TrackerSync"
LangString STR_LAUNCH_APP ${LANG_JAPANESE} "今すぐ TrackerSync を起動"
LangString STR_LAUNCH_APP ${LANG_KOREAN} "지금 TrackerSync 실행"

VIProductVersion "0.1.0.6"
VIAddVersionKey /LANG=${LANG_ENGLISH} "ProductName" "${APP_NAME}"
VIAddVersionKey /LANG=${LANG_ENGLISH} "FileDescription" "${APP_DISPLAY_NAME} Installer"
VIAddVersionKey /LANG=${LANG_ENGLISH} "CompanyName" "${APP_PUBLISHER}"
VIAddVersionKey /LANG=${LANG_ENGLISH} "FileVersion" "${APP_VERSION}"
VIAddVersionKey /LANG=${LANG_ENGLISH} "ProductVersion" "${APP_VERSION}"
VIAddVersionKey /LANG=${LANG_ENGLISH} "LegalCopyright" "MIT License"

Function .onInit
  ; Auto-pick installer language matching Windows UI language without interrupting flow
  !insertmacro MUI_LANGDLL_DISPLAY
FunctionEnd

Section "$(STR_SEC_CORE)" SecCore
  SectionIn RO

  SetOutPath "$INSTDIR"
  File "${PAYLOAD_DIR}\TrackerSync.exe"
  File "${PAYLOAD_DIR}\openvr_api.dll"
  File /nonfatal "${PAYLOAD_DIR}\manifest.vrmanifest"
  File /nonfatal "${PAYLOAD_DIR}\trackersync-qp-agent.apk"
  File "..\LICENSE"
  File "..\README.md"

  SetOutPath "$INSTDIR\assets"
  File "..\assets\icon.png"
  File "..\assets\trackersync.ico"

  SetOutPath "$INSTDIR\driver\trackersync"
  File /nonfatal "${PAYLOAD_DIR}\driver\trackersync\driver.vrdrivermanifest"
  SetOutPath "$INSTDIR\driver\trackersync\bin\win64"
  File /nonfatal "${PAYLOAD_DIR}\driver\trackersync\bin\win64\driver_trackersync.dll"

  SetOutPath "$INSTDIR"

  ; Write uninstaller
  WriteUninstaller "$INSTDIR\Uninstall.exe"

  ; Register in Windows Settings -> Apps / Add or Remove Programs
  ${GetSize} "$INSTDIR" "/S=0K" $0 $1 $2
  IntFmt $0 "0x%08X" $0

  WriteRegStr HKCU "${APP_UNINST_KEY}" "DisplayName" "${APP_DISPLAY_NAME}"
  WriteRegStr HKCU "${APP_UNINST_KEY}" "DisplayVersion" "${APP_VERSION}"
  WriteRegStr HKCU "${APP_UNINST_KEY}" "Publisher" "${APP_PUBLISHER}"
  WriteRegStr HKCU "${APP_UNINST_KEY}" "URLInfoAbout" "${APP_URL}"
  WriteRegStr HKCU "${APP_UNINST_KEY}" "DisplayIcon" "$INSTDIR\${APP_EXE},0"
  WriteRegStr HKCU "${APP_UNINST_KEY}" "InstallLocation" "$INSTDIR"
  WriteRegStr HKCU "${APP_UNINST_KEY}" "UninstallString" '"$INSTDIR\Uninstall.exe"'
  WriteRegStr HKCU "${APP_UNINST_KEY}" "QuietUninstallString" '"$INSTDIR\Uninstall.exe" /S'
  WriteRegDWORD HKCU "${APP_UNINST_KEY}" "NoModify" 1
  WriteRegDWORD HKCU "${APP_UNINST_KEY}" "NoRepair" 1
  WriteRegDWORD HKCU "${APP_UNINST_KEY}" "EstimatedSize" "$0"
SectionEnd

Section "$(STR_SEC_OVERLAY)" SecOverlay
  SetOutPath "$INSTDIR"
  ExecWait '"$INSTDIR\${APP_EXE}" --install-manifest' $0
SectionEnd

Section /o "$(STR_SEC_DRIVER)" SecDriver
  SetOutPath "$INSTDIR"
  ExecWait '"$INSTDIR\${APP_EXE}" --install-driver' $0
SectionEnd

Section "$(STR_SEC_SHORTCUTS)" SecShortcuts
  SetOutPath "$INSTDIR"
  CreateDirectory "$SMPROGRAMS\${APP_NAME}"
  CreateShortCut "$SMPROGRAMS\${APP_NAME}\${APP_NAME}.lnk" "$INSTDIR\${APP_EXE}" "" "$INSTDIR\${APP_EXE}" 0
  CreateShortCut "$SMPROGRAMS\${APP_NAME}\Uninstall ${APP_NAME}.lnk" "$INSTDIR\Uninstall.exe" "" "$INSTDIR\assets\trackersync.ico" 0
  CreateShortCut "$DESKTOP\${APP_NAME}.lnk" "$INSTDIR\${APP_EXE}" "" "$INSTDIR\${APP_EXE}" 0
SectionEnd

!insertmacro MUI_FUNCTION_DESCRIPTION_BEGIN
  !insertmacro MUI_DESCRIPTION_TEXT ${SecCore} "$(STR_DESC_CORE)"
  !insertmacro MUI_DESCRIPTION_TEXT ${SecOverlay} "$(STR_DESC_OVERLAY)"
  !insertmacro MUI_DESCRIPTION_TEXT ${SecDriver} "$(STR_DESC_DRIVER)"
  !insertmacro MUI_DESCRIPTION_TEXT ${SecShortcuts} "$(STR_DESC_SHORTCUTS)"
!insertmacro MUI_FUNCTION_DESCRIPTION_END

Section "Uninstall"
  ; Cleanly unregister SteamVR overlay & native driver before deleting binaries
  IfFileExists "$INSTDIR\${APP_EXE}" 0 +3
    ExecWait '"$INSTDIR\${APP_EXE}" --uninstall-driver' $0

  Delete "$DESKTOP\${APP_NAME}.lnk"
  Delete "$SMPROGRAMS\${APP_NAME}\${APP_NAME}.lnk"
  Delete "$SMPROGRAMS\${APP_NAME}\Uninstall ${APP_NAME}.lnk"
  RMDir "$SMPROGRAMS\${APP_NAME}"

  Delete "$INSTDIR\${APP_EXE}"
  Delete "$INSTDIR\openvr_api.dll"
  Delete "$INSTDIR\manifest.vrmanifest"
  Delete "$INSTDIR\trackersync-qp-agent.apk"
  Delete "$INSTDIR\LICENSE"
  Delete "$INSTDIR\README.md"
  Delete "$INSTDIR\Uninstall.exe"

  Delete "$INSTDIR\assets\icon.png"
  Delete "$INSTDIR\assets\trackersync.ico"
  RMDir "$INSTDIR\assets"

  Delete "$INSTDIR\driver\trackersync\bin\win64\driver_trackersync.dll"
  RMDir "$INSTDIR\driver\trackersync\bin\win64"
  RMDir "$INSTDIR\driver\trackersync\bin"
  Delete "$INSTDIR\driver\trackersync\driver.vrdrivermanifest"
  RMDir "$INSTDIR\driver\trackersync"
  RMDir "$INSTDIR\driver"

  ; Preserve user captures/ & config/ if present; remove root if empty
  RMDir "$INSTDIR"

  DeleteRegKey HKCU "${APP_UNINST_KEY}"
SectionEnd
