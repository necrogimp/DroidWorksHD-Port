@echo off
setlocal
call "C:\Program Files (x86)\Microsoft Visual Studio\2019\BuildTools\VC\Auxiliary\Build\vcvars32.bat" >nul
if errorlevel 1 (
    echo ERROR: Visual Studio 2019 x86 Build Tools not found!
    exit /b 1
)

for %%I in ("%~dp0..") do set "ROOT=%%~fI"
set "SRC=%ROOT%\src"
set "OUT=%ROOT%\build"
if not exist "%OUT%" mkdir "%OUT%"

pushd "%OUT%"
cl /nologo /O2 /MT /EHsc /W3 /D_CRT_SECURE_NO_WARNINGS /LD ^
   "%SRC%\dwhd_common.cpp" "%SRC%\dwhd_watchdog.cpp" "%SRC%\dwhd_renderer.cpp" ^
   "%SRC%\dwhd_hud.cpp" "%SRC%\dwhd_steam.cpp" "%SRC%\dwhd_purrnet.cpp" "%SRC%\dwhd_multiplayer.cpp" "%SRC%\dwhd_audio.cpp" ^
   "%SRC%\dwhd_dsound.cpp" "%SRC%\dwhd_hooks.cpp" "%SRC%\ddraw_main.cpp" ^
   /Fe:"%OUT%\ddraw.dll" ^
   /link /DEF:"%SRC%\ddraw.def" d3d11.lib dxgi.lib d3dcompiler.lib winmm.lib user32.lib gdi32.lib advapi32.lib ws2_32.lib winhttp.lib
if errorlevel 1 (
    popd
    echo DDRAW BUILD FAILED!
    exit /b 1
)

cl /nologo /O2 /MT /EHsc /W3 /D_CRT_SECURE_NO_WARNINGS ^
   "%SRC%\dwhd_launcher.cpp" "%SRC%\dwhd_updater.cpp" ^
   /Fe:"%OUT%\DroidWorksLauncher.exe" ^
   /link /SUBSYSTEM:WINDOWS user32.lib gdi32.lib shell32.lib winhttp.lib
if errorlevel 1 (
    popd
    echo LAUNCHER BUILD FAILED!
    exit /b 1
)

rc /nologo /fo "%OUT%\dwhd_installer.res" "%SRC%\dwhd_installer.rc"
if errorlevel 1 (
    popd
    echo INSTALLER RESOURCE BUILD FAILED!
    exit /b 1
)

cl /nologo /O2 /MT /EHsc /W3 /D_CRT_SECURE_NO_WARNINGS ^
   "%SRC%\dwhd_installer.cpp" "%SRC%\dwhd_updater.cpp" "%SRC%\dwhd_iso.cpp" ^
   "%OUT%\dwhd_installer.res" ^
   /Fe:"%OUT%\DroidWorksHD-Installer.exe" ^
   /link /SUBSYSTEM:WINDOWS user32.lib gdi32.lib shell32.lib ole32.lib advapi32.lib winhttp.lib
if errorlevel 1 (
    popd
    echo INSTALLER BUILD FAILED!
    exit /b 1
)
popd

echo BUILD SUCCEEDED: "%OUT%\ddraw.dll" + "%OUT%\DroidWorksLauncher.exe" + "%OUT%\DroidWorksHD-Installer.exe"
exit /b 0
