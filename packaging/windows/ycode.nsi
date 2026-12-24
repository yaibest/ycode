; ycode's Windows installer (NSIS 3, Unicode). tools/package-windows.ps1 builds it:
;   makensis /DVERSION=0.2.0 /DFILES=<files.nsh> /DUNFILES=<unfiles.nsh> /DOUT=<setup.exe> ycode.nsi
; FILES and UNFILES are the File and Delete lines for exactly what `cmake --install --component ycode` staged, so the
; uninstaller removes what it installed and nothing else, wherever the folder is.
;
; Per user, no administrator: %LOCALAPPDATA%\Programs\ycode, a Start menu shortcut, an entry in Settings > Apps
; (HKCU). The data directory (%USERPROFILE%\.ycode: threads, settings, backups) is kept on uninstall unless asked.
; A running ycode is closed first: the core (ycode.exe --core) keeps running after its last window, and Windows
; does not let a running executable be replaced.

Unicode true
ManifestDPIAware true
SetCompressor /SOLID lzma

!ifndef VERSION
  !error "VERSION is not defined (makensis /DVERSION=...)"
!endif
!ifndef FILES
  !error "FILES is not defined (makensis /DFILES=...)"
!endif
!ifndef UNFILES
  !error "UNFILES is not defined (makensis /DUNFILES=...)"
!endif
!ifndef OUT
  !define OUT "ycode-${VERSION}-windows-x64-setup.exe"
!endif

!define NAME "YCode"   ; what people see (the folder, the uninstall key and the executable stay ycode)
!define EXE "ycode.exe"
!define UNINST_KEY "Software\Microsoft\Windows\CurrentVersion\Uninstall\ycode"
!define ICON "${__FILEDIR__}/../icons/windows/AppIcon.ico"

Name "${NAME}"
OutFile "${OUT}"
InstallDir "$LOCALAPPDATA\Programs\ycode"
InstallDirRegKey HKCU "${UNINST_KEY}" "InstallLocation"
RequestExecutionLevel user
BrandingText "${NAME} ${VERSION}"

!ifndef NUMVERSION
  !define NUMVERSION "${VERSION}"
!endif
VIProductVersion "${NUMVERSION}.0"
VIAddVersionKey "ProductName" "${NAME}"
VIAddVersionKey "CompanyName" "yai.best"   ; (as ycode.rc says it)
VIAddVersionKey "ProductVersion" "${VERSION}"
VIAddVersionKey "FileVersion" "${NUMVERSION}"
VIAddVersionKey "FileDescription" "${NAME} installer"
VIAddVersionKey "LegalCopyright" "See NOTICE.txt"

!include "MUI2.nsh"
!include "LogicLib.nsh"
!include "FileFunc.nsh"

!define MUI_ICON "${ICON}"
!define MUI_UNICON "${ICON}"
!define MUI_ABORTWARNING
!define MUI_FINISHPAGE_RUN "$INSTDIR\${EXE}"
!define MUI_FINISHPAGE_RUN_TEXT "$(RunNow)"

!insertmacro MUI_PAGE_DIRECTORY
!insertmacro MUI_PAGE_COMPONENTS
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_PAGE_FINISH
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_COMPONENTS
!insertmacro MUI_UNPAGE_INSTFILES

!insertmacro MUI_LANGUAGE "English"
!insertmacro MUI_LANGUAGE "SimpChinese"

LangString RunNow ${LANG_ENGLISH} "Start YCode"
LangString RunNow ${LANG_SIMPCHINESE} "启动 YCode"
LangString Running ${LANG_ENGLISH} "YCode is running (its windows, or its background core that finishes agents' work).$\r$\n$\r$\nClose it now? Agents that are still working are stopped."
LangString Running ${LANG_SIMPCHINESE} "YCode 正在运行（窗口，或在后台把 agent 的工作做完的 core）。$\r$\n$\r$\n现在关闭它吗？还在工作的 agent 会被停止。"
LangString StillRunning ${LANG_ENGLISH} "YCode could not be closed. Quit it (command palette: Quit completely) and try again."
LangString StillRunning ${LANG_SIMPCHINESE} "没能关闭 YCode。请退出它（命令面板：完全退出）后再试。"
LangString SecApp ${LANG_ENGLISH} "YCode"
LangString SecApp ${LANG_SIMPCHINESE} "YCode"
LangString SecDesktop ${LANG_ENGLISH} "Desktop shortcut"
LangString SecDesktop ${LANG_SIMPCHINESE} "桌面快捷方式"
LangString SecData ${LANG_ENGLISH} "Also delete threads and settings (%USERPROFILE%\.ycode)"
LangString SecData ${LANG_SIMPCHINESE} "同时删除会话和设置（%USERPROFILE%\.ycode）"

!ifdef SIGN
  ; tools/package-windows.ps1 passes /DSIGN="<signtool command line>" when it signs; the uninstaller written into
  ; the installer is signed the same way (NSIS 3.08+)
  !uninstfinalize '${SIGN} "%1"' = 0
!endif

; ---- closing a running ycode ----

; $0: 1 if a ycode.exe of this user is running (tasklist prints an INFO line without the name when none is).
; Match by bare USERNAME (without USERDOMAIN\): under OpenSSH or workgroup/AzureAD sessions USERDOMAIN can differ from
; the token domain tasklist reports (e.g. WORKGROUP vs COMPUTERNAME).
!macro FIND_YCODE
  ReadEnvStr $R1 USERNAME
  nsExec::ExecToStack '"$SYSDIR\cmd.exe" /c ""$SYSDIR\tasklist.exe" /fi "imagename eq ${EXE}" /fi "username eq $R1" /nh /fo csv | "$SYSDIR\find.exe" /i "${EXE}""'
  Pop $0   ; find's exit code: 0 when it found a line
  Pop $1
  ${If} $0 == 0
    StrCpy $0 1
  ${Else}
    StrCpy $0 0
  ${EndIf}
!macroend

!macro CLOSE_YCODE
  !insertmacro FIND_YCODE
  ${If} $0 == 1
    MessageBox MB_OKCANCEL|MB_ICONEXCLAMATION "$(Running)" /SD IDOK IDOK +2
    Abort
    nsExec::Exec '"$SYSDIR\taskkill.exe" /f /t /im ${EXE} /fi "username eq $R1"'
    Pop $0
    Sleep 800
    !insertmacro FIND_YCODE
    ${If} $0 == 1
      MessageBox MB_OK|MB_ICONSTOP "$(StillRunning)" /SD IDOK
      Abort
    ${EndIf}
  ${EndIf}
!macroend

; ---- install ----

Section "!$(SecApp)" SecMain
  SectionIn RO
  !insertmacro CLOSE_YCODE
  ; an earlier version here: its own uninstaller removes exactly its files (and keeps the data: the data section is
  ; off when silent); _?= runs it in place and waits for it. It removes the desktop shortcut too: one that was there
  ; is made again below (an update, docs/releasing.md, keeps it)
  StrCpy $9 0
  ${If} ${FileExists} "$DESKTOP\YCode.lnk"
    StrCpy $9 1
  ${EndIf}
  ${If} ${FileExists} "$INSTDIR\uninstall.exe"
    ExecWait '"$INSTDIR\uninstall.exe" /S _?=$INSTDIR'
  ${EndIf}
  SetOutPath "$INSTDIR"
  !include "${FILES}"
  WriteUninstaller "$INSTDIR\uninstall.exe"

  CreateShortcut "$SMPROGRAMS\YCode.lnk" "$INSTDIR\${EXE}" "" "$INSTDIR\${EXE}" 0
  ${If} $9 == 1
    CreateShortcut "$DESKTOP\YCode.lnk" "$INSTDIR\${EXE}" "" "$INSTDIR\${EXE}" 0
  ${EndIf}

  WriteRegStr HKCU "${UNINST_KEY}" "DisplayName" "${NAME}"
  WriteRegStr HKCU "${UNINST_KEY}" "DisplayVersion" "${VERSION}"
  WriteRegStr HKCU "${UNINST_KEY}" "Publisher" "${NAME}"
  WriteRegStr HKCU "${UNINST_KEY}" "DisplayIcon" "$INSTDIR\${EXE},0"
  WriteRegStr HKCU "${UNINST_KEY}" "InstallLocation" "$INSTDIR"
  WriteRegStr HKCU "${UNINST_KEY}" "UninstallString" '"$INSTDIR\uninstall.exe"'
  WriteRegStr HKCU "${UNINST_KEY}" "QuietUninstallString" '"$INSTDIR\uninstall.exe" /S'
  WriteRegDWORD HKCU "${UNINST_KEY}" "NoModify" 1
  WriteRegDWORD HKCU "${UNINST_KEY}" "NoRepair" 1
  ${GetSize} "$INSTDIR" "/S=0K" $0 $1 $2
  IntFmt $0 "0x%08X" $0
  WriteRegDWORD HKCU "${UNINST_KEY}" "EstimatedSize" "$0"
SectionEnd

Section /o "$(SecDesktop)" SecDesktopLink
  CreateShortcut "$DESKTOP\YCode.lnk" "$INSTDIR\${EXE}" "" "$INSTDIR\${EXE}" 0
SectionEnd

; the in-app update (core/update/update.c) runs this installer with /S, and YCODE_UPDATE_RELAUNCH=1 in its
; environment when the person asked to restart: YCode started again once it is in place
Function .onInstSuccess
  ReadEnvStr $0 YCODE_UPDATE_RELAUNCH
  ${If} $0 == 1
    Exec '"$INSTDIR\${EXE}"'
  ${EndIf}
FunctionEnd

; ---- uninstall ----

Section "un.$(SecApp)" UnSecMain
  SectionIn RO
  !insertmacro CLOSE_YCODE
  !include "${UNFILES}"
  Delete "$INSTDIR\uninstall.exe"
  RMDir "$INSTDIR"   ; only if empty: never removes files it did not put there
  Delete "$SMPROGRAMS\YCode.lnk"
  Delete "$DESKTOP\YCode.lnk"
  DeleteRegKey HKCU "${UNINST_KEY}"
SectionEnd

Section /o "un.$(SecData)" UnSecData
  RMDir /r "$PROFILE\.ycode"
SectionEnd
