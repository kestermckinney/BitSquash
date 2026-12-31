Unicode true
RequestExecutionLevel user
!include "MUI2.nsh"
!include "LogicLib.nsh"
!include "x64.nsh"
!include "WinMessages.nsh"
!include "Sections.nsh"

!ifndef BITSQUASH_BUILD
    !error "Pass the configured CMake build folder as BITSQUASH_BUILD."
!endif
!include "${BITSQUASH_BUILD}\installer-version.nsh"
!define MENU_CLSID "{C529EFFD-70CC-4F80-8F41-DAAC3D5F3DF3}"
!define PREVIEW_CLSID "{5B18E27E-BAC7-4D1C-BEA3-EBD3918593AD}"
!define PREVIEW_KEY "shellex\{8895B1C6-B41F-4C1C-A562-0D564250836F}"
!define UNINSTALL_KEY "Software\Microsoft\Windows\CurrentVersion\Uninstall\BitSquash"

Name "BitSquash"
OutFile "BitSquash-${BITSQUASH_VERSION}-Windows-x64-Setup.exe"
InstallDir "$LOCALAPPDATA\Programs\BitSquash"
InstallDirRegKey HKCU "Software\BitSquash\Install" "Path"
ShowInstDetails show

!define MUI_ICON "..\..\assets\BitSquash.ico"
!define MUI_UNICON "..\..\assets\BitSquash.ico"
!define MUI_WELCOMEFINISHPAGE_BITMAP "installer-sidebar.bmp"
!define MUI_UNWELCOMEFINISHPAGE_BITMAP "installer-sidebar.bmp"
!define MUI_HEADERIMAGE
!define MUI_HEADERIMAGE_RIGHT
!define MUI_HEADERIMAGE_BITMAP "installer-header.bmp"
!define MUI_HEADERIMAGE_UNBITMAP "installer-header.bmp"
!insertmacro MUI_PAGE_WELCOME
!insertmacro MUI_PAGE_LICENSE "..\..\LICENSE"
!insertmacro MUI_PAGE_COMPONENTS
!insertmacro MUI_PAGE_INSTFILES
!define MUI_FINISHPAGE_RUN "$INSTDIR\app\BitSquash.exe"
!insertmacro MUI_PAGE_FINISH
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES
!insertmacro MUI_LANGUAGE "English"

Function un.onInit
    SetRegView 64
FunctionEnd

; Puts the folder of the bitsquash command on the PATH of the user, or takes it off.
!macro CommandLinePath mode
    ExecWait '$\"$WINDIR\Sysnative\WindowsPowerShell\v1.0\powershell.exe$\" -NoProfile -NonInteractive -ExecutionPolicy Bypass -File $\"$INSTDIR\app\CommandLine.ps1$\" -Mode ${mode} -Folder $\"$INSTDIR\bin$\"' $0
    SendMessage ${HWND_BROADCAST} ${WM_SETTINGCHANGE} 0 "STR:Environment" /TIMEOUT=5000
!macroend

Section "BitSquash" SecApp
    SectionIn RO
    SetShellVarContext current
    SetRegView 64
    ${IfNot} ${FileExists} "$INSTDIR\app\BitSquash.exe"
    ${AndIf} ${FileExists} "$INSTDIR\app.previous\BitSquash.exe"
        ClearErrors
        Rename "$INSTDIR\app.previous" "$INSTDIR\app"
        ${If} ${Errors}
            SetErrorLevel 1
            Abort "Could not recover the previous BitSquash installation."
        ${EndIf}
    ${EndIf}
    RMDir /r "$INSTDIR\app.next"
    RMDir /r "$INSTDIR\app.previous"
    SetOutPath "$INSTDIR\app.next"
    ClearErrors
    File /r "${BITSQUASH_BUILD}\deploy\Release\*"
    File "CommandLine.ps1"
    ${If} ${Errors}
        SetOutPath "$INSTDIR"
        RMDir /r "$INSTDIR\app.next"
        SetErrorLevel 1
        Abort "Could not stage the BitSquash application files."
    ${EndIf}
    SetOutPath "$INSTDIR"
    ${If} ${FileExists} "$INSTDIR\app\BitSquash.exe"
        ClearErrors
        Rename "$INSTDIR\app" "$INSTDIR\app.previous"
        ${If} ${Errors}
            RMDir /r "$INSTDIR\app.next"
            SetErrorLevel 1
            Abort "Close BitSquash and its Explorer preview, then run setup again."
        ${EndIf}
    ${EndIf}
    ClearErrors
    Rename "$INSTDIR\app.next" "$INSTDIR\app"
    ${If} ${Errors}
        Rename "$INSTDIR\app.previous" "$INSTDIR\app"
        SetErrorLevel 1
        Abort "Could not replace the BitSquash application files."
    ${EndIf}
    RMDir /r "$INSTDIR\app.previous"
    CreateDirectory "$SMPROGRAMS\BitSquash"
    CreateShortCut "$SMPROGRAMS\BitSquash\BitSquash.lnk" "$INSTDIR\app\BitSquash.exe"
    CreateShortCut "$DESKTOP\BitSquash.lnk" "$INSTDIR\app\BitSquash.exe"
    WriteRegStr HKCU "Software\Classes\Applications\BitSquash.exe" "FriendlyAppName" "BitSquash"
    WriteRegStr HKCU "Software\Classes\Applications\BitSquash.exe\SupportedTypes" ".zip" ""
    WriteRegStr HKCU "Software\Classes\Applications\BitSquash.exe\SupportedTypes" ".7z" ""
    WriteRegStr HKCU "Software\Classes\Applications\BitSquash.exe\SupportedTypes" ".tar" ""
    WriteRegStr HKCU "Software\Classes\Applications\BitSquash.exe\shell\open\command" "" '$\"$INSTDIR\app\BitSquash.exe$\" $\"%1$\"'
    WriteUninstaller "$INSTDIR\uninst.exe"
    CreateShortCut "$SMPROGRAMS\BitSquash\Uninstall.lnk" "$INSTDIR\uninst.exe"
    WriteRegStr HKCU "Software\BitSquash\Install" "Path" "$INSTDIR"
    WriteRegStr HKCU "${UNINSTALL_KEY}" "DisplayName" "BitSquash"
    WriteRegStr HKCU "${UNINSTALL_KEY}" "DisplayVersion" "${BITSQUASH_VERSION}"
    WriteRegStr HKCU "${UNINSTALL_KEY}" "DisplayIcon" "$INSTDIR\app\BitSquash.exe"
    WriteRegStr HKCU "${UNINSTALL_KEY}" "UninstallString" '$\"$INSTDIR\uninst.exe$\"'
    WriteRegStr HKCU "${UNINSTALL_KEY}" "QuietUninstallString" '$\"$INSTDIR\uninst.exe$\" /S'
SectionEnd

!macro ExplorerVerb target verb label
    WriteRegStr HKCU "Software\Classes\${target}\shell\BitSquash.${verb}" "" "${label}"
    WriteRegStr HKCU "Software\Classes\${target}\shell\BitSquash.${verb}" "MultiSelectModel" "Single"
    WriteRegStr HKCU "Software\Classes\${target}\shell\BitSquash.${verb}\command" "" \
        '$\"$INSTDIR\app\BitSquash.exe$\" --explorer ${verb} $\"%1$\"'
!macroend

!macro ClassicArchiveVerbs mode extension
    !if "${mode}" == "install"
        !insertmacro ExplorerVerb "SystemFileAssociations\${extension}" "open" "Open in BitSquash"
        !insertmacro ExplorerVerb "SystemFileAssociations\${extension}" "extract" "Extract with BitSquash..."
        !insertmacro ExplorerVerb "SystemFileAssociations\${extension}" "extract-here" "Extract here with BitSquash"
        !insertmacro ExplorerVerb "SystemFileAssociations\${extension}" "extract-desktop" "Extract to Desktop with BitSquash"
        !insertmacro ExplorerVerb "SystemFileAssociations\${extension}" "test" "Test with BitSquash"
    !else
        DeleteRegKey HKCU "Software\Classes\SystemFileAssociations\${extension}\shell\BitSquash.open"
        DeleteRegKey HKCU "Software\Classes\SystemFileAssociations\${extension}\shell\BitSquash.extract"
        DeleteRegKey HKCU "Software\Classes\SystemFileAssociations\${extension}\shell\BitSquash.extract-here"
        DeleteRegKey HKCU "Software\Classes\SystemFileAssociations\${extension}\shell\BitSquash.extract-desktop"
        DeleteRegKey HKCU "Software\Classes\SystemFileAssociations\${extension}\shell\BitSquash.test"
    !endif
!macroend

!macro ClassicArchiveTypes mode
    !insertmacro ClassicArchiveVerbs "${mode}" ".zip"
    !insertmacro ClassicArchiveVerbs "${mode}" ".7z"
    !insertmacro ClassicArchiveVerbs "${mode}" ".tar"
    !insertmacro ClassicArchiveVerbs "${mode}" ".gz"
    !insertmacro ClassicArchiveVerbs "${mode}" ".bz2"
    !insertmacro ClassicArchiveVerbs "${mode}" ".xz"
    !insertmacro ClassicArchiveVerbs "${mode}" ".zst"
    !insertmacro ClassicArchiveVerbs "${mode}" ".br"
    !insertmacro ClassicArchiveVerbs "${mode}" ".rar"
    !insertmacro ClassicArchiveVerbs "${mode}" ".cab"
    !insertmacro ClassicArchiveVerbs "${mode}" ".iso"
    !insertmacro ClassicArchiveVerbs "${mode}" ".tgz"
!macroend

; The menu that also works for several files and folders. It comes from a DLL that Explorer loads.
!macro ClassicMenu target
    WriteRegStr HKCU "Software\Classes\${target}\shell\BitSquash" "MUIVerb" "BitSquash"
    WriteRegStr HKCU "Software\Classes\${target}\shell\BitSquash" "MultiSelectModel" "Player"
    WriteRegStr HKCU "Software\Classes\${target}\shell\BitSquash" "ExplorerCommandHandler" "${MENU_CLSID}"
!macroend

; Explorer can keep the DLL loaded. Windows does not delete such a file, but lets it move out of the way.
!macro RemoveMenuFile folder
    Delete "$INSTDIR\menu\*.tmp"
    Delete "$INSTDIR\menu\BitSquashExplorer.dll"
    ${If} ${FileExists} "$INSTDIR\menu\BitSquashExplorer.dll"
        GetTempFileName $0 "${folder}"
        Delete "$0"
        Rename "$INSTDIR\menu\BitSquashExplorer.dll" "$0"
    ${EndIf}
    RMDir "$INSTDIR\menu"
!macroend

!macro RemoveClassicVerbs
    DeleteRegKey HKCU "Software\Classes\*\shell\BitSquash"
    DeleteRegKey HKCU "Software\Classes\Directory\shell\BitSquash"
    DeleteRegKey HKCU "Software\Classes\CLSID\${MENU_CLSID}"
    DeleteRegKey HKCU "Software\Classes\*\shell\BitSquash.compress"
    DeleteRegKey HKCU "Software\Classes\*\shell\BitSquash.checksums"
    DeleteRegKey HKCU "Software\Classes\Directory\shell\BitSquash.compress"
    !insertmacro ClassicArchiveTypes "remove"
!macroend

Section "Explorer Menus" SecMenus
    SetRegView 64
!ifdef BITSQUASH_SIGNED_MSIX
    SetOutPath "$INSTDIR\app"
    File "${BITSQUASH_BUILD}\BitSquashExplorer.msix"
    ExecWait '$\"$WINDIR\Sysnative\WindowsPowerShell\v1.0\powershell.exe$\" -NoProfile -NonInteractive -ExecutionPolicy Bypass -File $\"$INSTDIR\app\ExplorerPackage.ps1$\" -Mode Install' $0
    ${If} $0 == 0
        !insertmacro RemoveClassicVerbs
        !insertmacro RemoveMenuFile "$INSTDIR\menu"
        Goto explorerDone
    ${EndIf}
    DetailPrint "Modern Explorer registration failed. Installing classic Explorer commands."
!endif
    !insertmacro RemoveClassicVerbs
    !insertmacro RemoveMenuFile "$INSTDIR\menu"
    ; Explorer on Arm PCs cannot use the x64 menu.
    StrCpy $1 "BitSquashExplorer.dll"
    ${If} ${IsNativeARM64}
        StrCpy $1 "BitSquashExplorerArm64.dll"
    ${EndIf}
    ; Outside the app folder, so that a loaded menu does not stop the next update.
    CreateDirectory "$INSTDIR\menu"
    ClearErrors
    CopyFiles /SILENT "$INSTDIR\app\$1" "$INSTDIR\menu\BitSquashExplorer.dll"
    ${If} ${Errors}
    ${OrIfNot} ${FileExists} "$INSTDIR\menu\BitSquashExplorer.dll"
        DetailPrint "Could not install the Explorer menu. Installing commands for single files instead."
        !insertmacro ExplorerVerb "*" "compress" "Compress with BitSquash..."
        !insertmacro ExplorerVerb "Directory" "compress" "Compress with BitSquash..."
        !insertmacro ExplorerVerb "*" "checksums" "Calculate checksums with BitSquash..."
        !insertmacro ClassicArchiveTypes "install"
    ${Else}
        WriteRegStr HKCU "Software\Classes\CLSID\${MENU_CLSID}" "" "BitSquash Explorer Menu"
        WriteRegStr HKCU "Software\Classes\CLSID\${MENU_CLSID}\InprocServer32" "" "$INSTDIR\menu\BitSquashExplorer.dll"
        WriteRegStr HKCU "Software\Classes\CLSID\${MENU_CLSID}\InprocServer32" "ThreadingModel" "Apartment"
        !insertmacro ClassicMenu "*"
        !insertmacro ClassicMenu "Directory"
    ${EndIf}
!ifdef BITSQUASH_SIGNED_MSIX
explorerDone:
!endif
    System::Call 'shell32::SHChangeNotify(i 0x08000000, i 0, p 0, p 0)'
SectionEnd

; Remembers the preview that each type had, so that uninstalling can bring it back.
!macro PreviewType mode extension previous
    ReadRegStr $0 HKCU "Software\Classes\${extension}\${PREVIEW_KEY}" ""
    !if "${mode}" == "install"
        ${If} $0 != "${PREVIEW_CLSID}"
            WriteRegStr HKCU "Software\BitSquash\Install" "${previous}" "$0"
        ${EndIf}
        WriteRegStr HKCU "Software\Classes\${extension}\${PREVIEW_KEY}" "" "${PREVIEW_CLSID}"
    !else
        ${If} $0 == "${PREVIEW_CLSID}"
            ReadRegStr $0 HKCU "Software\BitSquash\Install" "${previous}"
            ${If} $0 == ""
                DeleteRegValue HKCU "Software\Classes\${extension}\${PREVIEW_KEY}" ""
                DeleteRegKey /ifempty HKCU "Software\Classes\${extension}\${PREVIEW_KEY}"
            ${Else}
                WriteRegStr HKCU "Software\Classes\${extension}\${PREVIEW_KEY}" "" "$0"
            ${EndIf}
        ${EndIf}
    !endif
!macroend

!macro PreviewTypes mode
    !insertmacro PreviewType "${mode}" ".zip" "PreviousZipPreview"
    !insertmacro PreviewType "${mode}" ".7z" "PreviousPreview.7z"
    !insertmacro PreviewType "${mode}" ".tar" "PreviousPreview.tar"
    !insertmacro PreviewType "${mode}" ".tgz" "PreviousPreview.tgz"
    !insertmacro PreviewType "${mode}" ".gz" "PreviousPreview.gz"
    !insertmacro PreviewType "${mode}" ".tbz2" "PreviousPreview.tbz2"
    !insertmacro PreviewType "${mode}" ".bz2" "PreviousPreview.bz2"
    !insertmacro PreviewType "${mode}" ".txz" "PreviousPreview.txz"
    !insertmacro PreviewType "${mode}" ".xz" "PreviousPreview.xz"
!macroend

Section /o "Explorer Previews" SecPreviews
    SetRegView 64
    WriteRegStr HKCU "Software\Classes\CLSID\${PREVIEW_CLSID}" "" "BitSquash Archive Preview"
    WriteRegStr HKCU "Software\Classes\CLSID\${PREVIEW_CLSID}" "AppID" "{6D2B5079-2F0B-48DD-AB7F-97CEC514D30B}"
    ; Explorer on Arm PCs cannot use the x64 preview.
    StrCpy $1 "BitSquashExplorerPreview.dll"
    ${If} ${IsNativeARM64}
    ${AndIf} ${FileExists} "$INSTDIR\app\BitSquashExplorerPreviewArm64.dll"
        StrCpy $1 "BitSquashExplorerPreviewArm64.dll"
    ${EndIf}
    WriteRegStr HKCU "Software\Classes\CLSID\${PREVIEW_CLSID}\InprocServer32" "" "$INSTDIR\app\$1"
    WriteRegStr HKCU "Software\Classes\CLSID\${PREVIEW_CLSID}\InprocServer32" "ThreadingModel" "Apartment"
    WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\PreviewHandlers" "${PREVIEW_CLSID}" "BitSquash Archive Preview"
    !insertmacro PreviewTypes "install"
    System::Call 'shell32::SHChangeNotify(i 0x08000000, i 0, p 0, p 0)'
SectionEnd

Section /o "Command Line" SecCommandLine
    ; A folder of its own, because the app folder has BitSquash.exe, which would open the window.
    SetOutPath "$INSTDIR\bin"
    File "bitsquash.cmd"
    SetOutPath "$INSTDIR"
    !insertmacro CommandLinePath Install
    ${If} $0 != 0
        DetailPrint "Could not add the bitsquash command to the PATH."
    ${EndIf}
SectionEnd

; Setup starts with the command line ticked when it is installed. Clearing the box removes it.
Section "-RemoveCommandLine"
    ${IfNot} ${SectionIsSelected} ${SecCommandLine}
    ${AndIf} ${FileExists} "$INSTDIR\bin\bitsquash.cmd"
        !insertmacro CommandLinePath Uninstall
        Delete "$INSTDIR\bin\bitsquash.cmd"
        RMDir "$INSTDIR\bin"
    ${EndIf}
SectionEnd

Function .onInit
    SetRegView 64
    ${If} ${FileExists} "$INSTDIR\bin\bitsquash.cmd"
        !insertmacro SelectSection ${SecCommandLine}
    ${EndIf}
FunctionEnd

LangString DescApp ${LANG_ENGLISH} "The BitSquash app, with shortcuts on the desktop and in the Start menu. Always installed."
LangString DescMenus ${LANG_ENGLISH} "Adds BitSquash to the menu you see when you right-click files, folders and archives in File Explorer."
LangString DescPreviews ${LANG_ENGLISH} "Shows what is inside ZIP, 7z and TAR archives in the Preview pane of File Explorer. Press Alt+P there to show the pane."
LangString DescCommandLine ${LANG_ENGLISH} "Lets you type bitsquash in Command Prompt, PowerShell or a script to work with archives. Adds a folder to your PATH."
!insertmacro MUI_FUNCTION_DESCRIPTION_BEGIN
    !insertmacro MUI_DESCRIPTION_TEXT ${SecApp} $(DescApp)
    !insertmacro MUI_DESCRIPTION_TEXT ${SecMenus} $(DescMenus)
    !insertmacro MUI_DESCRIPTION_TEXT ${SecPreviews} $(DescPreviews)
    !insertmacro MUI_DESCRIPTION_TEXT ${SecCommandLine} $(DescCommandLine)
!insertmacro MUI_FUNCTION_DESCRIPTION_END

Section "Uninstall"
    SetShellVarContext current
    SetRegView 64
    ${If} ${FileExists} "$INSTDIR\app\ExplorerPackage.ps1"
    ExecWait '$\"$WINDIR\Sysnative\WindowsPowerShell\v1.0\powershell.exe$\" -NoProfile -NonInteractive -ExecutionPolicy Bypass -File $\"$INSTDIR\app\ExplorerPackage.ps1$\" -Mode Uninstall' $0
        ${If} $0 != 0
            SetErrorLevel 1
            Abort "Could not unregister the BitSquash Explorer package."
        ${EndIf}
    ${EndIf}
    ${If} ${FileExists} "$INSTDIR\bin\bitsquash.cmd"
        !insertmacro CommandLinePath Uninstall
        Delete "$INSTDIR\bin\bitsquash.cmd"
        RMDir "$INSTDIR\bin"
    ${EndIf}
    Delete "$DESKTOP\BitSquash.lnk"
    Delete "$SMPROGRAMS\BitSquash\BitSquash.lnk"
    Delete "$SMPROGRAMS\BitSquash\Uninstall.lnk"
    RMDir "$SMPROGRAMS\BitSquash"
    !insertmacro RemoveClassicVerbs
    !insertmacro RemoveMenuFile "$TEMP"
    System::Call 'shell32::SHChangeNotify(i 0x08000000, i 0, p 0, p 0)'
    DeleteRegKey HKCU "Software\Classes\Applications\BitSquash.exe"
    DeleteRegKey HKCU "${UNINSTALL_KEY}"
    !insertmacro PreviewTypes "remove"
    DeleteRegValue HKCU "Software\Microsoft\Windows\CurrentVersion\PreviewHandlers" "${PREVIEW_CLSID}"
    DeleteRegKey HKCU "Software\Classes\CLSID\${PREVIEW_CLSID}"
    DeleteRegKey HKCU "Software\BitSquash\Install"
    RMDir /r "$INSTDIR\app"
    Delete "$INSTDIR\uninst.exe"
    RMDir "$INSTDIR"
SectionEnd
