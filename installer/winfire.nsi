; ============================================================================
; WinFire NSIS 3 installer
;
; Build through scripts\build_installer.ps1. The build script passes
; APP_VERSION and numeric APP_FILE_VERSION come from build_installer.ps1.
; ============================================================================

Unicode true

!if ${NSIS_PACKEDVERSION} < 0x03000000
  !error "NSIS 3 or newer is required"
!endif

!ifndef APP_VERSION
  !error "APP_VERSION is required (use scripts\\build_installer.ps1)"
!endif
!ifndef APP_FILE_VERSION
  !error "APP_FILE_VERSION is required (use scripts\\build_installer.ps1)"
!endif

!cd "${__FILEDIR__}"

!include "FileFunc.nsh"
!include "LogicLib.nsh"
!include "MUI2.nsh"
!include "x64.nsh"

!define APP_NAME "微火五笔输入法"
!define APP_NAME_EN "WinFire"
!define APP_PUBLISHER "WinFire Project"
!define APP_URL "https://github.com/limalivy/WinFire"
!define APP_ID "{F1RE0000-0000-0000-0000-00000000APP1}"
!define UNINSTALL_KEY "Software\Microsoft\Windows\CurrentVersion\Uninstall\${APP_ID}_is1"
!define RUN_KEY "Software\Microsoft\Windows\CurrentVersion\Run"
!define TSF_DLL_NAME "fire_tsf_${APP_VERSION}.dll"

Name "${APP_NAME} ${APP_VERSION}"
Caption "${APP_NAME} ${APP_VERSION} 安装程序"
UninstallCaption "${APP_NAME} 卸载程序"
OutFile "..\dist\WinFire-Setup.exe"
InstallDir "$PROGRAMFILES64\WinFire"
RequestExecutionLevel admin
ManifestDPIAware true
ManifestSupportedOS all
CRCCheck force
SetCompressor /SOLID lzma
SetCompressorDictSize 32
SetDatablockOptimize on
ShowInstDetails show
ShowUninstDetails show
BrandingText "WinFire · NSIS 3"

VIProductVersion "${APP_FILE_VERSION}"
VIAddVersionKey "ProductName" "${APP_NAME}"
VIAddVersionKey "ProductVersion" "${APP_VERSION}"
VIAddVersionKey "FileDescription" "${APP_NAME} 安装程序"
VIAddVersionKey "FileVersion" "${APP_VERSION}"
VIAddVersionKey "CompanyName" "${APP_PUBLISHER}"
VIAddVersionKey "LegalCopyright" "WinFire Project"

!define MUI_ICON "..\resources\icons\winfire.ico"
!define MUI_UNICON "..\resources\icons\winfire.ico"
!define MUI_ABORTWARNING
!define MUI_FINISHPAGE_RUN "$INSTDIR\fire_config.exe"
!define MUI_FINISHPAGE_RUN_FUNCTION LaunchConfigAsUser
!define MUI_FINISHPAGE_RUN_TEXT "启动配置工具"
!define MUI_FINISHPAGE_REBOOTLATER_DEFAULT

!insertmacro MUI_PAGE_WELCOME
!insertmacro MUI_PAGE_DIRECTORY
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_PAGE_FINISH

!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES

!insertmacro MUI_LANGUAGE "SimpChinese"
!insertmacro MUI_LANGUAGE "English"

LangString PlatformUnsupported 2052 "WinFire 仅支持 64 位 Windows。"
LangString PlatformUnsupported 1033 "WinFire supports 64-bit Windows only."
LangString PrepareStatus 2052 "正在准备安装并结束旧版后台进程..."
LangString PrepareStatus 1033 "Preparing installation and stopping old background processes..."
LangString CompleteStatus 2052 "正在注册输入法并构建词库..."
LangString CompleteStatus 1033 "Registering the input method and building the dictionary..."
LangString InstallMaintenanceFailed 2052 "安装文件已写入，但输入法注册或初始化失败。请查看安装详情；可重试安装或从“程序和功能”卸载。"
LangString InstallMaintenanceFailed 1033 "Files were installed, but registration or initialization failed. Review the details, then retry or uninstall from Apps & Features."
LangString UninstallDataPrompt 2052 "是否删除用户数据（配置、词库、输入统计和日志）？$\r$\n$\r$\n选择“否”将保留 $UserDataDir，以便将来重装。"
LangString UninstallDataPrompt 1033 "Delete user data (configuration, dictionaries, statistics, and logs)?$\r$\n$\r$\nChoosing No preserves $UserDataDir for a future reinstall."
LangString UninstallMaintenanceFailed 2052 "卸载清理失败，程序注册信息将保留以便重试。请查看卸载详情。"
LangString UninstallMaintenanceFailed 1033 "Cleanup failed. Registration information is being kept so the uninstall can be retried. Review the details."

Var UserDataDir
Var LocalDataDir
Var DeleteUserData

Function .onInit
  ${IfNot} ${RunningX64}
    MessageBox MB_ICONSTOP "$(PlatformUnsupported)"
    Abort
  ${EndIf}

  SetShellVarContext current
  SetRegView 64
  InitPluginsDir

  ; InstallDirRegKey does not honor SetRegView, so read the existing 64-bit
  ; Add/Remove Programs entry explicitly. This also migrates Inno installs.
  ReadRegStr $0 HKLM "${UNINSTALL_KEY}" "InstallLocation"
  ${If} $0 != ""
    StrCpy $INSTDIR $0
  ${EndIf}
FunctionEnd

Function RunPrepareInstall
  DetailPrint "$(PrepareStatus)"
  ${If} ${RunningX64}
    ${DisableX64FSRedirection}
  ${EndIf}
  nsExec::ExecToLog '"$SYSDIR\WindowsPowerShell\v1.0\powershell.exe" -NoLogo -NoProfile -NonInteractive -ExecutionPolicy Bypass -File "$PLUGINSDIR\winfire-maintenance.ps1" -Action PrepareInstall -InstallDir "$INSTDIR"'
  Pop $0
  ${If} ${RunningX64}
    ${EnableX64FSRedirection}
  ${EndIf}
  ${If} $0 == "3010"
    SetRebootFlag true
  ${ElseIf} $0 != "0"
    IfSilent +2
      MessageBox MB_ICONSTOP "$(InstallMaintenanceFailed)"
    SetErrorLevel 1
    Abort
  ${EndIf}
FunctionEnd

Function RunCompleteInstall
  DetailPrint "$(CompleteStatus)"
  ${If} ${RunningX64}
    ${DisableX64FSRedirection}
  ${EndIf}
  nsExec::ExecToLog '"$SYSDIR\WindowsPowerShell\v1.0\powershell.exe" -NoLogo -NoProfile -NonInteractive -ExecutionPolicy Bypass -File "$INSTDIR\winfire-maintenance.ps1" -Action CompleteInstall -InstallDir "$INSTDIR" -CurrentTsfDll "${TSF_DLL_NAME}"'
  Pop $0
  ${If} ${RunningX64}
    ${EnableX64FSRedirection}
  ${EndIf}
  ${If} $0 == "3010"
    SetRebootFlag true
  ${ElseIf} $0 != "0"
    IfSilent +2
      MessageBox MB_ICONSTOP "$(InstallMaintenanceFailed)"
    SetErrorLevel 1
    Abort
  ${EndIf}
FunctionEnd

Function LaunchBackendAsUser
  ${If} ${RunningX64}
    ${DisableX64FSRedirection}
  ${EndIf}
  nsExec::ExecToLog '"$SYSDIR\WindowsPowerShell\v1.0\powershell.exe" -NoLogo -NoProfile -NonInteractive -ExecutionPolicy Bypass -File "$INSTDIR\winfire-maintenance.ps1" -Action LaunchUserBackend -InstallDir "$INSTDIR"'
  Pop $0
  ${If} ${RunningX64}
    ${EnableX64FSRedirection}
  ${EndIf}
  ${If} $0 != "0"
    DetailPrint "Could not launch fire_dictd as the interactive user (exit code $0)"
  ${EndIf}
FunctionEnd

Function LaunchConfigAsUser
  ${If} ${RunningX64}
    ${DisableX64FSRedirection}
  ${EndIf}
  nsExec::ExecToLog '"$SYSDIR\WindowsPowerShell\v1.0\powershell.exe" -NoLogo -NoProfile -NonInteractive -ExecutionPolicy Bypass -File "$INSTDIR\winfire-maintenance.ps1" -Action LaunchUserConfig -InstallDir "$INSTDIR"'
  Pop $0
  ${If} ${RunningX64}
    ${EnableX64FSRedirection}
  ${EndIf}
  ${If} $0 != "0"
    MessageBox MB_ICONEXCLAMATION "配置工具无法以登录用户身份启动（错误码 $0）。可稍后从安装目录手动启动。"
  ${EndIf}
FunctionEnd

Section "-Main" SEC_MAIN
  SetShellVarContext current
  SetRegView 64
  SetOverwrite on

  SetOutPath "$PLUGINSDIR"
  File /oname=winfire-maintenance.ps1 "winfire-maintenance.ps1"
  Call RunPrepareInstall

  SetOutPath "$INSTDIR"
  ; Keep a protected copy available for the unelevated interactive-user phase
  ; and as an uninstall retry anchor. It is deleted only after cleanup commits.
  File /oname=winfire-maintenance.ps1 "winfire-maintenance.ps1"
  File /oname=config.default.json "..\resources\config.default.json"
  File /oname=${TSF_DLL_NAME} "..\windows\tsf\x64\Release\fire_tsf.dll"
  ; Stage independent EXEs under versioned names. The maintenance script
  ; promotes them to canonical names, or schedules replacement on reboot when
  ; an old running image cannot be overwritten.
  File /oname=fire_config.pending-${APP_VERSION}.exe "..\windows\config\x64\Release\fire_config.exe"
  File /oname=fire_dictd.pending-${APP_VERSION}.exe "..\windows\dictd\x64\Release\fire_dictd.exe"
  File /oname=tablebuilder.pending-${APP_VERSION}.exe "staging\tablebuilder.exe"

  SetOutPath "$INSTDIR\tables"
  File "..\resources\wb_table.txt"
  File "..\resources\wb_98_table.txt"
  File "..\resources\py_table.txt"

  ; Write recovery/uninstall metadata before the registration step. If TSF
  ; registration fails, the partial install remains repairable and removable.
  WriteUninstaller "$INSTDIR\uninstall.exe"

  WriteRegStr HKLM "${UNINSTALL_KEY}" "DisplayName" "${APP_NAME}"
  WriteRegStr HKLM "${UNINSTALL_KEY}" "DisplayVersion" "${APP_VERSION}"
  WriteRegStr HKLM "${UNINSTALL_KEY}" "Publisher" "${APP_PUBLISHER}"
  WriteRegStr HKLM "${UNINSTALL_KEY}" "DisplayIcon" "$INSTDIR\fire_config.exe"
  WriteRegStr HKLM "${UNINSTALL_KEY}" "InstallLocation" "$INSTDIR"
  WriteRegStr HKLM "${UNINSTALL_KEY}" "UninstallString" '"$INSTDIR\uninstall.exe"'
  ; The waiting wrapper makes an explicit temporary copy and invokes it with
  ; _?=$INSTDIR, preserving the real 0/1/3010 result without forcing the
  ; installed uninstaller to defer its own deletion until reboot.
  WriteRegStr HKLM "${UNINSTALL_KEY}" "QuietUninstallString" '"$SYSDIR\WindowsPowerShell\v1.0\powershell.exe" -NoLogo -NoProfile -NonInteractive -ExecutionPolicy Bypass -File "$INSTDIR\winfire-maintenance.ps1" -Action QuietUninstall -InstallDir "$INSTDIR"'
  WriteRegStr HKLM "${UNINSTALL_KEY}" "URLInfoAbout" "${APP_URL}"
  WriteRegDWORD HKLM "${UNINSTALL_KEY}" "NoModify" 1
  WriteRegDWORD HKLM "${UNINSTALL_KEY}" "NoRepair" 1
  SectionGetSize ${SEC_MAIN} $0
  WriteRegDWORD HKLM "${UNINSTALL_KEY}" "EstimatedSize" $0

  Call RunCompleteInstall

  ; The previous installer skipped this in silent mode; preserve that behavior.
  IfSilent StartBackendDone
    Call LaunchBackendAsUser
  StartBackendDone:

  ; 3010 is the Windows deployment convention for success with reboot needed.
  IfRebootFlag 0 InstallerResultDone
    IfSilent 0 InstallerResultDone
      SetErrorLevel 3010
  InstallerResultDone:
SectionEnd

Function un.onInit
  SetShellVarContext current
  SetRegView 64
  InitPluginsDir

  ReadRegStr $UserDataDir HKLM "Software\WinFire" "UserDataDir"
  ${If} $UserDataDir == ""
    StrCpy $UserDataDir "$APPDATA\WinFire"
  ${EndIf}
  ReadRegStr $LocalDataDir HKLM "Software\WinFire" "LocalDataDir"
  ${If} $LocalDataDir == ""
    StrCpy $LocalDataDir "$LOCALAPPDATA\WinFire"
  ${EndIf}
  StrCpy $DeleteUserData "0"

  ; Silent uninstall preserves data by default. /PURGE=1 opts into deletion.
  ${GetParameters} $0
  ClearErrors
  ${GetOptions} $0 "/PURGE=" $1
  IfErrors UninstallOptionsDone
  ${If} $1 == "1"
    StrCpy $DeleteUserData "1"
  ${EndIf}
  UninstallOptionsDone:
FunctionEnd

Function un.RunProgramCleanup
  ${If} ${RunningX64}
    ${DisableX64FSRedirection}
  ${EndIf}
  nsExec::ExecToLog '"$SYSDIR\WindowsPowerShell\v1.0\powershell.exe" -NoLogo -NoProfile -NonInteractive -ExecutionPolicy Bypass -File "$PLUGINSDIR\winfire-maintenance.ps1" -Action UninstallProgram -InstallDir "$INSTDIR"'
  Pop $0
  ${If} ${RunningX64}
    ${EnableX64FSRedirection}
  ${EndIf}
  ${If} $0 == "3010"
    SetRebootFlag true
  ${ElseIf} $0 != "0"
    IfSilent +2
      MessageBox MB_ICONSTOP "$(UninstallMaintenanceFailed)"
    SetErrorLevel 1
    Abort
  ${EndIf}
FunctionEnd

Function un.RunDataCleanup
  ${If} ${RunningX64}
    ${DisableX64FSRedirection}
  ${EndIf}
  nsExec::ExecToLog '"$SYSDIR\WindowsPowerShell\v1.0\powershell.exe" -NoLogo -NoProfile -NonInteractive -ExecutionPolicy Bypass -File "$PLUGINSDIR\winfire-maintenance.ps1" -Action RemoveUserData -InstallDir "$INSTDIR" -UserDataDir "$UserDataDir" -LocalDataDir "$LocalDataDir"'
  Pop $0
  ${If} ${RunningX64}
    ${EnableX64FSRedirection}
  ${EndIf}
  ${If} $0 == "3010"
    SetRebootFlag true
  ${ElseIf} $0 != "0"
    IfSilent +2
      MessageBox MB_ICONSTOP "$(UninstallMaintenanceFailed)"
    SetErrorLevel 1
    Abort
  ${EndIf}
FunctionEnd

Section "Uninstall"
  SetShellVarContext current
  SetRegView 64

  ${If} $DeleteUserData != "1"
    IfSilent UninstallDataChoiceDone
    MessageBox MB_ICONQUESTION|MB_YESNO|MB_DEFBUTTON2 "$(UninstallDataPrompt)" IDNO UninstallDataChoiceDone
    StrCpy $DeleteUserData "1"
  ${EndIf}
  UninstallDataChoiceDone:

  SetOutPath "$PLUGINSDIR"
  File /oname=winfire-maintenance.ps1 "winfire-maintenance.ps1"
  Call un.RunProgramCleanup

  ${If} $DeleteUserData == "1"
    Call un.RunDataCleanup
  ${EndIf}

  ; Commit uninstall metadata only after every fallible cleanup action has
  ; succeeded. Until here, uninstall.exe and ARP remain valid retry anchors.
  DeleteRegValue HKLM "${RUN_KEY}" "WinFireDictd"
  DeleteRegKey HKLM "Software\WinFire"
  DeleteRegKey HKLM "${UNINSTALL_KEY}"

  ; Explicit fallback for systems where the maintenance script could only
  ; schedule locked files. Never recursively delete an arbitrary $INSTDIR.
  Delete /REBOOTOK "$INSTDIR\fire_tsf*.dll"
  Delete /REBOOTOK "$INSTDIR\fire_dictd.exe"
  Delete /REBOOTOK "$INSTDIR\fire_config.exe"
  Delete /REBOOTOK "$INSTDIR\tablebuilder.exe"
  Delete /REBOOTOK "$INSTDIR\*.pending-*.exe"
  Delete /REBOOTOK "$INSTDIR\unins???.exe"
  Delete /REBOOTOK "$INSTDIR\unins???.dat"
  Delete /REBOOTOK "$INSTDIR\unins???.msg"
  Delete /REBOOTOK "$INSTDIR\config.default.json"
  Delete /REBOOTOK "$INSTDIR\winfire-maintenance.ps1"
  Delete /REBOOTOK "$INSTDIR\uninstall.exe"
  Delete /REBOOTOK "$INSTDIR\.winfire-reboot-required"
  RMDir /r /REBOOTOK "$INSTDIR\tables"
  RMDir /REBOOTOK "$INSTDIR"

  IfRebootFlag 0 UninstallerResultDone
    IfSilent 0 UninstallerResultDone
      SetErrorLevel 3010
  UninstallerResultDone:

  SetAutoClose true
SectionEnd
