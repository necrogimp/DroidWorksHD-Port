@echo off
setlocal
for %%I in ("%~dp0..") do set "ROOT=%%~fI"
set "VER=%~1"
if "%VER%"=="" set "VER=1.0.0"

call "%~dp0build.bat"
if errorlevel 1 exit /b 1

set "STAGE=%ROOT%\build\release_stage"
set "ZIP=%ROOT%\build\DroidWorksHD-v%VER%.zip"
set "VER_EXE=%ROOT%\build\DroidWorksHD-Installer-v%VER%.exe"

if exist "%STAGE%" rmdir /S /Q "%STAGE%"
if exist "%ZIP%" del /F /Q "%ZIP%"
if exist "%VER_EXE%" del /F /Q "%VER_EXE%"
mkdir "%STAGE%\patch"

copy /Y "%ROOT%\build\DroidWorksHD-Installer.exe" "%VER_EXE%" >nul
copy /Y "%ROOT%\build\DroidWorksHD-Installer.exe" "%STAGE%\DroidWorksHD-Installer-v%VER%.exe" >nul
copy /Y "%ROOT%\build\ddraw.dll" "%STAGE%\patch\ddraw.dll" >nul
copy /Y "%ROOT%\build\DroidWorksLauncher.exe" "%STAGE%\patch\DroidWorksLauncher.exe" >nul
copy /Y "%ROOT%\config\DroidWorksHD.ini" "%STAGE%\patch\DroidWorksHD.ini" >nul
copy /Y "%ROOT%\config\LISEZMOI_FR.txt" "%STAGE%\patch\LISEZMOI_FR.txt" >nul
copy /Y "%ROOT%\README.md" "%STAGE%\README.md" >nul

powershell -NoProfile -Command "Compress-Archive -Path '%STAGE%\*' -DestinationPath '%ZIP%' -Force"
if errorlevel 1 (
    echo ZIP PACKAGING FAILED!
    exit /b 1
)

echo RELEASE PACKAGED: "%ZIP%"
exit /b 0
