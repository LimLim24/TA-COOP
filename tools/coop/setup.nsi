# SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
# SPDX-License-Identifier: GPL-3.0-only
Unicode true
RequestExecutionLevel user
Name "TA-COOP ${VERSION}"
OutFile "${OUTPUT}"
InstallDir "$LOCALAPPDATA\Programs\TA-COOP\${VERSION}"
SetCompressor zlib
!include "MUI2.nsh"
!define KEY "Software\Microsoft\Windows\CurrentVersion\Uninstall\TA-COOP-${VERSION}"
!insertmacro MUI_PAGE_INSTFILES
!define MUI_FINISHPAGE_RUN
!define MUI_FINISHPAGE_RUN_FUNCTION Launch
!define MUI_FINISHPAGE_RUN_TEXT "Open TA-COOP"
!insertmacro MUI_PAGE_FINISH
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES
!insertmacro MUI_LANGUAGE "English"

Section
  SetOutPath "$INSTDIR"
  File /r "${PAYLOAD}/*"
  WriteUninstaller "$INSTDIR\Uninstall.exe"
  CreateShortcut "$DESKTOP\TA-COOP.lnk" "$INSTDIR\python\pythonw.exe" '-E -s -B "$INSTDIR\coop\desktop.py"' "$INSTDIR\engine\open-annihilation.exe"
  CreateShortcut "$SMPROGRAMS\TA-COOP.lnk" "$INSTDIR\python\pythonw.exe" '-E -s -B "$INSTDIR\coop\desktop.py"' "$INSTDIR\engine\open-annihilation.exe"
  WriteRegStr HKCU "${KEY}" "DisplayName" "TA-COOP ${VERSION}"
  WriteRegStr HKCU "${KEY}" "DisplayVersion" "${VERSION}"
  WriteRegStr HKCU "${KEY}" "DisplayIcon" "$INSTDIR\engine\open-annihilation.exe"
  WriteRegStr HKCU "${KEY}" "UninstallString" '"$INSTDIR\Uninstall.exe"'
  WriteRegStr HKCU "Software\TA-COOP" "Current" "$INSTDIR"
SectionEnd

Function Launch
  ExecShell "open" "$SMPROGRAMS\TA-COOP.lnk"
FunctionEnd

Section "Uninstall"
  ReadRegStr $0 HKCU "Software\TA-COOP" "Current"
  StrCmp $0 "$INSTDIR" 0 skip
  Delete "$DESKTOP\TA-COOP.lnk"
  Delete "$SMPROGRAMS\TA-COOP.lnk"
  DeleteRegValue HKCU "Software\TA-COOP" "Current"
  skip:
  DeleteRegKey HKCU "${KEY}"
  !include "${CLEANUP}"
  Delete "$INSTDIR\Uninstall.exe"
  RMDir "$INSTDIR"
SectionEnd
