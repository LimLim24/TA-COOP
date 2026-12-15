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
  ; pythonw directly, with no command window: the room's window is all the
  ; host sees. The working folder is the payload's, set above.
  ExecWait '"$PLUGINSDIR\python\pythonw.exe" -E -s -B "tools\coop\web\room.py"' $0
  IfErrors 0 +2
    MessageBox MB_ICONSTOP "Could not start the battle room."
  SetOutPath "$TEMP"
SectionEnd
