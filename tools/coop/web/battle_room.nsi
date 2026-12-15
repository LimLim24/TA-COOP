# SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
# SPDX-License-Identifier: GPL-3.0-only
Unicode true
RequestExecutionLevel user
Name "TA-COOP Browser Battles"
OutFile "${OUTPUT}"
SilentInstall silent
SetCompressor zlib

Section
  InitPluginsDir
  SetOutPath "$PLUGINSDIR"
  File /r "${PAYLOAD}/*"
  ClearErrors
  ExecWait '"$SYSDIR\cmd.exe" /D /C "Start battle room.cmd"' $0
  IfErrors 0 +2
    MessageBox MB_ICONSTOP "Could not start the battle room."
  SetOutPath "$TEMP"
SectionEnd
