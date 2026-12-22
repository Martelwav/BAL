; Installeur Windows de BAL — La Boîte A Live (NSIS, compilable sous Linux avec makensis)
;   makensis -DVERSION=1.1.0 -DBUILDDIR=../../build-win/BAL_artefacts/Release installer/windows/BAL.nsi
Unicode true
SetCompressor /SOLID lzma

!ifndef VERSION
  !define VERSION "1.10.5"
!endif
!ifndef BUILDDIR
  !define BUILDDIR "..\..\build-win\BAL_artefacts\Release"
!endif
!define APPNAME "La Boîte A Live"
!define EXENAME "La Boite A Live.exe"
!define REGKEY "Software\Microsoft\Windows\CurrentVersion\Uninstall\BAL"

Name "${APPNAME} ${VERSION}"
OutFile "..\..\dist\Installer BAL ${VERSION}.exe"
InstallDir "$LOCALAPPDATA\Programs\BAL"
RequestExecutionLevel user
BrandingText "BAL ${VERSION} · made by French AV"
VIProductVersion "${VERSION}.0"
VIAddVersionKey /LANG=1036 "ProductName" "La Boîte A Live (BAL)"
VIAddVersionKey /LANG=1036 "CompanyName" "French AV"
VIAddVersionKey /LANG=1036 "LegalCopyright" "made by French AV · AGPLv3"
VIAddVersionKey /LANG=1036 "FileDescription" "Installation de BAL"
VIAddVersionKey /LANG=1036 "FileVersion" "${VERSION}"
VIAddVersionKey /LANG=1036 "Comments" "Conçu par French AV — développé avec Claude (Anthropic)"

!include "MUI2.nsh"
!define MUI_ICON "..\..\Resources\icon.ico"
!define MUI_UNICON "..\..\Resources\icon.ico"
!define MUI_WELCOMEPAGE_TITLE "BAL — La Boîte A Live ${VERSION}"
!define MUI_WELCOMEPAGE_TEXT "Hôte de plugins pour le spectacle vivant : racks d'effets VST3, sandbox anti-crash, snapshots, MIDI / OSC, timecode, lecteur audio avec cue list et pads.$\r$\n$\r$\nAucun droit administrateur n'est nécessaire.$\r$\n$\r$\nmade by French AV"
!define MUI_FINISHPAGE_RUN "$INSTDIR\${EXENAME}"
!define MUI_FINISHPAGE_RUN_TEXT "Lancer BAL"
!define MUI_FINISHPAGE_SHOWREADME "$INSTDIR\LISEZMOI.txt"
!define MUI_FINISHPAGE_SHOWREADME_TEXT "Lire le guide de démarrage"

!insertmacro MUI_PAGE_WELCOME
!insertmacro MUI_PAGE_COMPONENTS
!insertmacro MUI_PAGE_DIRECTORY
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_PAGE_FINISH
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES
!insertmacro MUI_LANGUAGE "French"

Section "BAL" SecMain
  SetOutPath "$INSTDIR"
  File "${BUILDDIR}\${EXENAME}"
  File "/oname=LISEZMOI.txt" "..\..\LISEZMOI.txt"
  File "/oname=icon.ico" "..\..\Resources\icon.ico"

  ; session de démonstration + sons
  SetOutPath "$DOCUMENTS\BAL\Exemples"
  File "..\..\Examples\Demo_Concert.bal"
  SetOutPath "$DOCUMENTS\BAL\Exemples\Audio"
  File "..\..\Examples\Audio\*.wav"

  ; raccourcis
  CreateDirectory "$SMPROGRAMS\BAL"
  ; « BAL » en tête : la recherche Windows le trouve en tapant BAL (l'ancien raccourci est retiré)
  Delete "$SMPROGRAMS\BAL\La Boîte A Live.lnk"
  Delete "$DESKTOP\La Boîte A Live.lnk"
  Delete "$DESKTOP\BAL - La Boîte A Live.lnk"
  CreateShortcut "$SMPROGRAMS\BAL\BAL - La Boîte A Live.lnk" "$INSTDIR\${EXENAME}" "" "$INSTDIR\icon.ico"
  CreateShortcut "$SMPROGRAMS\BAL\Session de démonstration.lnk" "$DOCUMENTS\BAL\Exemples\Demo_Concert.bal"
  CreateShortcut "$SMPROGRAMS\BAL\Désinstaller BAL.lnk" "$INSTDIR\Desinstaller BAL.exe"
  CreateShortcut "$DESKTOP\BAL - La Boîte A Live.lnk" "$INSTDIR\${EXENAME}" "" "$INSTDIR\icon.ico"

  ; fichiers .bal (utilisateur courant)
  WriteRegStr HKCU "Software\Classes\.bal" "" "BAL.Session"
  WriteRegStr HKCU "Software\Classes\BAL.Session" "" "Session BAL"
  WriteRegStr HKCU "Software\Classes\BAL.Session\DefaultIcon" "" "$INSTDIR\icon.ico"
  WriteRegStr HKCU "Software\Classes\BAL.Session\shell\open\command" "" '"$INSTDIR\${EXENAME}" "%1"'

  ; désinstallation
  WriteUninstaller "$INSTDIR\Desinstaller BAL.exe"
  WriteRegStr HKCU "${REGKEY}" "DisplayName" "BAL - La Boîte A Live"
  WriteRegStr HKCU "${REGKEY}" "DisplayVersion" "${VERSION}"
  WriteRegStr HKCU "${REGKEY}" "Publisher" "French AV"
  WriteRegStr HKCU "${REGKEY}" "DisplayIcon" "$INSTDIR\icon.ico"
  WriteRegStr HKCU "${REGKEY}" "UninstallString" '"$INSTDIR\Desinstaller BAL.exe"'
  WriteRegDWORD HKCU "${REGKEY}" "NoModify" 1
  WriteRegDWORD HKCU "${REGKEY}" "NoRepair" 1
  System::Call 'shell32::SHChangeNotify(i 0x08000000, i 0, p 0, p 0)'
SectionEnd

; Télécommande (téléphone / tablette) : autoriser BAL à recevoir les connexions du réseau local.
; Sans cette règle, Windows bloque le téléphone (surtout si le Wi-Fi est classé « public »).
Section "Télécommande : autoriser BAL dans le pare-feu Windows" SecFirewall
  ExecShellWait "runas" "netsh" 'advfirewall firewall delete rule name="BAL - La Boite A Live"' SW_HIDE
  ExecShellWait "runas" "netsh" 'advfirewall firewall add rule name="BAL - La Boite A Live" dir=in action=allow program="$INSTDIR\${EXENAME}" enable=yes profile=any' SW_HIDE
SectionEnd

Section "Uninstall"
  Delete "$INSTDIR\${EXENAME}"
  Delete "$INSTDIR\LISEZMOI.txt"
  Delete "$INSTDIR\icon.ico"
  Delete "$INSTDIR\Desinstaller BAL.exe"
  RMDir "$INSTDIR"
  Delete "$SMPROGRAMS\BAL\*.lnk"
  RMDir "$SMPROGRAMS\BAL"
  Delete "$DESKTOP\La Boîte A Live.lnk"
  Delete "$DESKTOP\BAL - La Boîte A Live.lnk"
  DeleteRegKey HKCU "Software\Classes\BAL.Session"
  DeleteRegValue HKCU "Software\Classes\.bal" ""
  DeleteRegKey HKCU "${REGKEY}"
  ExecShellWait "runas" "netsh" 'advfirewall firewall delete rule name="BAL - La Boite A Live"' SW_HIDE
  ; les sessions, sons et réglages de l'utilisateur sont conservés
SectionEnd
