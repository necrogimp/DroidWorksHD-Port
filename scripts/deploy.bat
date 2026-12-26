@echo off
setlocal
set ROOT=%~dp0..
set TARGET=D:\Star Wars DroidWorks HD
if not "%~1"=="" set TARGET=%~1

call "%~dp0build.bat"
if errorlevel 1 exit /b 1

echo Deploying to "%TARGET%"...
copy /Y "%ROOT%\build\ddraw.dll" "%TARGET%\ddraw.dll" >nul
copy /Y "%ROOT%\build\DroidWorksLauncher.exe" "%TARGET%\DroidWorksLauncher.exe" >nul
copy /Y "%ROOT%\config\Lancer DroidWorks HD.bat" "%TARGET%\Lancer DroidWorks HD.bat" >nul
copy /Y "%ROOT%\config\LISEZMOI_FR.txt" "%TARGET%\LISEZMOI_FR.txt" >nul
echo DEPLOY SUCCEEDED!
exit /b 0
