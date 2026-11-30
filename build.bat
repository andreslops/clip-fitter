@echo off
rem Builds the app with Visual Studio's compiler, CMake and Ninja, and puts it in app\.
rem Usage: build.bat            the app
rem        build.bat selftest   a test build (build-selftest\), which drives itself and reports
setlocal
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul 2>nul
rem UTF-8, so that ninja can read cl's localized "included file" lines and track headers.
chcp 65001 >nul
cd /d "%~dp0"

set "DIR=build"
set "OPTIONS="
if /i "%~1"=="selftest" set "DIR=build-selftest"
if /i "%~1"=="selftest" set "OPTIONS=-DSELFTEST=ON"
if not exist "%DIR%\build.ninja" (
  cmake -S . -B "%DIR%" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_COMPILER=cl %OPTIONS% || exit /b 1
)
cmake --build "%DIR%" || exit /b 1
if /i "%~1"=="selftest" exit /b 0

if not exist app mkdir app
copy /y "%DIR%\ClipFitter.exe" app\ >nul || exit /b 1
copy /y "%DIR%\*.dll" app\ >nul || exit /b 1
copy /y "%DIR%\ffmpeg-libraries-LICENSE.txt" app\ >nul || exit /b 1
echo built app\ClipFitter.exe
