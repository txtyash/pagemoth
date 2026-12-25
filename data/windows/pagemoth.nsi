; The Windows installer. scripts/package.sh runs:
;   makensis -DVERSION=x.y.z -DSOURCE=<folder to install> -DOUTFILE=<setup.exe> pagemoth.nsi
; It installs for the current user only, so it needs no administrator.
Unicode true
!include "MUI2.nsh"

Name "Pagemoth"
OutFile "${OUTFILE}"
InstallDir "$LOCALAPPDATA\Programs\Pagemoth"
InstallDirRegKey HKCU "Software\Pagemoth" "InstallDir"
RequestExecutionLevel user
SetCompressor /SOLID lzma

VIProductVersion "${VERSION}.0"
VIAddVersionKey "ProductName" "Pagemoth"
VIAddVersionKey "FileDescription" "Pagemoth setup"
VIAddVersionKey "FileVersion" "${VERSION}"
VIAddVersionKey "ProductVersion" "${VERSION}"
VIAddVersionKey "LegalCopyright" "GNU AGPL v3 or later"

!define MUI_ICON "pagemoth.ico"
!define MUI_UNICON "pagemoth.ico"
!define MUI_FINISHPAGE_RUN "$INSTDIR\pagemoth.exe"
!insertmacro MUI_PAGE_DIRECTORY
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_PAGE_FINISH
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES
!insertmacro MUI_LANGUAGE "English"

!define UNINSTALL "Software\Microsoft\Windows\CurrentVersion\Uninstall\Pagemoth"
!define APP "Software\Classes\Applications\pagemoth.exe"

Section
	SetOutPath "$INSTDIR"
	File /r "${SOURCE}\*"
	WriteUninstaller "$INSTDIR\uninstall.exe"
	CreateShortcut "$SMPROGRAMS\Pagemoth.lnk" "$INSTDIR\pagemoth.exe"

	; Offered under "Open with"; which program is the default stays the user's choice.
	WriteRegStr HKCU "${APP}" "FriendlyAppName" "Pagemoth"
	WriteRegStr HKCU "${APP}\shell\open\command" "" '"$INSTDIR\pagemoth.exe" "%1"'
	WriteRegStr HKCU "${APP}\SupportedTypes" ".pdf" ""
	WriteRegStr HKCU "${APP}\SupportedTypes" ".epub" ""
	WriteRegStr HKCU "${APP}\SupportedTypes" ".cbz" ""
	WriteRegStr HKCU "${APP}\SupportedTypes" ".xps" ""

	WriteRegStr HKCU "Software\Pagemoth" "InstallDir" "$INSTDIR"
	WriteRegStr HKCU "${UNINSTALL}" "DisplayName" "Pagemoth"
	WriteRegStr HKCU "${UNINSTALL}" "DisplayVersion" "${VERSION}"
	WriteRegStr HKCU "${UNINSTALL}" "DisplayIcon" "$INSTDIR\pagemoth.exe"
	WriteRegStr HKCU "${UNINSTALL}" "Publisher" "Pagemoth contributors"
	WriteRegStr HKCU "${UNINSTALL}" "UninstallString" '"$INSTDIR\uninstall.exe"'
	WriteRegStr HKCU "${UNINSTALL}" "QuietUninstallString" '"$INSTDIR\uninstall.exe" /S'
	WriteRegDWORD HKCU "${UNINSTALL}" "NoModify" 1
	WriteRegDWORD HKCU "${UNINSTALL}" "NoRepair" 1
SectionEnd

Section "Uninstall"
	; Only what was installed: the folder may be one the user chose.
	Delete "$INSTDIR\pagemoth.exe"
	Delete "$INSTDIR\README.md"
	Delete "$INSTDIR\config.example"
	RMDir /r "$INSTDIR\licences"
	Delete "$INSTDIR\uninstall.exe"
	RMDir "$INSTDIR"
	Delete "$SMPROGRAMS\Pagemoth.lnk"
	DeleteRegKey HKCU "${APP}"
	DeleteRegKey HKCU "${UNINSTALL}"
	DeleteRegKey HKCU "Software\Pagemoth"
SectionEnd
