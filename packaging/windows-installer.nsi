; ETHDAW_R1 Windows installer (NSIS)
; Build: makensis windows-installer.nsi   (run from this directory;
;         app files must be staged at ../dist/win-stage/ETHDAW_R1)
Unicode true

!include "MUI2.nsh"

Name "ETHDAW_R1"
OutFile "ETHDAW_R1-Setup.exe"
InstallDir "$LOCALAPPDATA\Programs\ETHDAW_R1"
RequestExecutionLevel user
SetCompressor /SOLID lzma

!define MUI_ICON "..\\resources\\ethdaw.ico"
!define MUI_UNICON "..\\resources\\ethdaw.ico"
!define MUI_ABORTWARNING
!insertmacro MUI_PAGE_WELCOME
!insertmacro MUI_PAGE_LICENSE "..\LICENSE"
!insertmacro MUI_PAGE_DIRECTORY
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_PAGE_FINISH
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES
!insertmacro MUI_LANGUAGE "Japanese"
!insertmacro MUI_LANGUAGE "English"

Section "ETHDAW_R1" SecMain
    SetOutPath "$INSTDIR"
    File /r "..\dist\win-stage\ETHDAW_R1\*.*"
    WriteUninstaller "$INSTDIR\uninstall.exe"
    CreateDirectory "$SMPROGRAMS\ETHDAW_R1"
    CreateShortcut "$SMPROGRAMS\ETHDAW_R1\ETHDAW_R1.lnk" "$INSTDIR\ethdaw_gui.exe"
    CreateShortcut "$SMPROGRAMS\ETHDAW_R1\Uninstall ETHDAW_R1.lnk" "$INSTDIR\uninstall.exe"
    WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\ETHDAW_R1" "DisplayName" "ETHDAW_R1"
    WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\ETHDAW_R1" "UninstallString" '"$INSTDIR\uninstall.exe"'
    WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\ETHDAW_R1" "DisplayVersion" "0.8.1"
    WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\ETHDAW_R1" "Publisher" "ETHDAW_R1 Contributors"
SectionEnd

Section "Desktop shortcut" SecDesktop
    CreateShortcut "$DESKTOP\ETHDAW_R1.lnk" "$INSTDIR\ethdaw_gui.exe"
SectionEnd

Section "Uninstall"
    DeleteRegKey HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\ETHDAW_R1"
    Delete "$DESKTOP\ETHDAW_R1.lnk"
    RMDir /r "$SMPROGRAMS\ETHDAW_R1"
    RMDir /r "$INSTDIR"
SectionEnd
