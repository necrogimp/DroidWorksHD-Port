@echo off
setlocal
call "C:\Program Files (x86)\Microsoft Visual Studio\2019\BuildTools\VC\Auxiliary\Build\vcvars32.bat" >nul
if errorlevel 1 exit /b 1

set ROOT=%~dp0..
set SRC=%ROOT%\src
set TESTS=%ROOT%\tests
set OUT=%ROOT%\build
if not exist "%OUT%" mkdir "%OUT%"

pushd "%OUT%"
cl /nologo /O2 /MT /EHsc /W3 /D_CRT_SECURE_NO_WARNINGS /DDWHD_MP_HEADLESS_TEST ^
   /I"%SRC%" "%TESTS%\test_mp_protocol.cpp" "%SRC%\dwhd_multiplayer.cpp" "%SRC%\dwhd_common.cpp" ^
   /Fe:"%OUT%\test_mp_protocol.exe" ^
   /link ws2_32.lib
if errorlevel 1 (
    popd
    echo TEST BUILD FAILED!
    exit /b 1
)

"%OUT%\test_mp_protocol.exe"
set RC=%errorlevel%
popd
exit /b %RC%
