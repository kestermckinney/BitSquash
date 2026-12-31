@echo off
setlocal
set "BITSQUASH_BUILD=%~dp0..\..\build\windows-x64"
if not "%~1"=="" set "BITSQUASH_BUILD=%~1"
set "BITSQUASH_VCVARS=vcvars64.bat"
if /i "%PROCESSOR_ARCHITECTURE%"=="ARM64" set "BITSQUASH_VCVARS=vcvarsarm64_amd64.bat"
if not defined VCINSTALLDIR (
    for /f "usebackq delims=" %%I in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do call "%%I\VC\Auxiliary\Build\%BITSQUASH_VCVARS%"
)
cmake --build "%BITSQUASH_BUILD%" --config Release --target deploy || exit /b 1
set "BITSQUASH_NSIS_MSIX="
if defined BITSQUASH_SIGNING_THUMBPRINT (
    if not exist "%BITSQUASH_BUILD%\explorer-package\AppxManifest.xml" exit /b 1
    if not defined WindowsSdkVerBinPath exit /b 1
    "%WindowsSdkVerBinPath%x64\makeappx.exe" pack /o /nv /d "%BITSQUASH_BUILD%\explorer-package" /p "%BITSQUASH_BUILD%\BitSquashExplorer.msix" || exit /b 1
    "%WindowsSdkVerBinPath%x64\signtool.exe" sign /fd SHA256 /sha1 "%BITSQUASH_SIGNING_THUMBPRINT%" /tr http://timestamp.digicert.com /td SHA256 "%BITSQUASH_BUILD%\BitSquashExplorer.msix" "%BITSQUASH_BUILD%\deploy\Release\BitSquash.exe" "%BITSQUASH_BUILD%\deploy\Release\bitsquash-cli.exe" "%BITSQUASH_BUILD%\deploy\Release\BitSquashExplorer.dll" "%BITSQUASH_BUILD%\deploy\Release\BitSquashExplorerPreview.dll" || exit /b 1
    if exist "%BITSQUASH_BUILD%\deploy\Release\BitSquashExplorerPreviewArm64.dll" "%WindowsSdkVerBinPath%x64\signtool.exe" sign /fd SHA256 /sha1 "%BITSQUASH_SIGNING_THUMBPRINT%" /tr http://timestamp.digicert.com /td SHA256 "%BITSQUASH_BUILD%\deploy\Release\BitSquashExplorerArm64.dll" "%BITSQUASH_BUILD%\deploy\Release\BitSquashExplorerPreviewArm64.dll" || exit /b 1
    set "BITSQUASH_NSIS_MSIX=/DBITSQUASH_SIGNED_MSIX"
)
makensis %BITSQUASH_NSIS_MSIX% "/DBITSQUASH_BUILD=%BITSQUASH_BUILD%" "%~dp0setupscript.nsi" || exit /b 1
if defined BITSQUASH_SIGNING_THUMBPRINT (
    for /f tokens^=2^ delims^=^" %%V in ('findstr BITSQUASH_VERSION "%BITSQUASH_BUILD%\installer-version.nsh"') do (
        "%WindowsSdkVerBinPath%x64\signtool.exe" sign /fd SHA256 /sha1 "%BITSQUASH_SIGNING_THUMBPRINT%" /tr http://timestamp.digicert.com /td SHA256 "%~dp0BitSquash-%%V-Windows-x64-Setup.exe" || exit /b 1
    )
)
