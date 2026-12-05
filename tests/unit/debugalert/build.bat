@echo off
setlocal enabledelayedexpansion
rem YR_DEBUG_ALERT (src/core/yr_log.h) unit test. Calls MSVC directly, separate from the engine targets.
rem   build.bat           debug build (NDEBUG off, logs on): no dialog -> log and go on, count, dialog hook (continue / break),
rem                       threads, debugger check; then run
rem   build.bat dialog    same build, also drives the real Windows dialog (src/platform/yr_debug_alert_pc.cpp) from a
rem                       watcher thread: one dialog at a time, "do not show again", break. Dialogs flash on screen.
rem   build.bat ndk       Android NDK clang++ aarch64 build (no dialog: log only): build only, run on the device with adb
rem   build.bat web       em++ build run with node (no dialog: log only, stdout = console)
rem Run without a debugger: with one attached every alert breaks (that is the intended behavior).
rem
rem NOTE: keep this file pure ASCII.

set "ROOT=%~dp0..\..\.."
for %%I in ("%ROOT%") do set "ROOT=%%~fI"
set "MODE=%~1"
if "%MODE%"=="" set "MODE=check"
set "OUT=%ROOT%\build\unit\debugalert\%MODE%"
if "%MODE%"=="dialog" set "OUT=%ROOT%\build\unit\debugalert\check"
if not exist "%OUT%\" mkdir "%OUT%"
if "%MODE%"=="ndk" goto :ndk
if "%MODE%"=="web" goto :web

if defined VCToolsInstallDir goto :have_vc
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`call "%VSWHERE%" -latest -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul 2>nul || exit /b 1
:have_vc

set "FLAGS=/nologo /std:c++17 /utf-8 /W4 /WX /permissive- /EHs-c- /D_HAS_EXCEPTIONS=0 /D_CRT_SECURE_NO_WARNINGS /DYR_PLATFORM_WINDOWS /Od /MTd /Zi /I"%ROOT%\src\core""
cl %FLAGS% /MP /Fe:"%OUT%\test_debugalert.exe" /Fo:"%OUT%\\" /Fd:"%OUT%\\" "%~dp0test_debugalert.cpp" "%ROOT%\src\platform\yr_debug_alert_pc.cpp" "%ROOT%\src\core\yr_log.cpp" "%ROOT%\src\core\yr_published.cpp" "%ROOT%\src\core\yr_array.cpp" "%ROOT%\src\core\yr_map.cpp" "%ROOT%\src\core\yr_string.cpp" user32.lib || exit /b 1
if "%MODE%"=="dialog" (
    "%OUT%\test_debugalert.exe" dialog
    exit /b !ERRORLEVEL!
)
"%OUT%\test_debugalert.exe"
exit /b %ERRORLEVEL%

:ndk
set "NDK=%LOCALAPPDATA%\Android\Sdk\ndk\27.3.13750724"
"%NDK%\toolchains\llvm\prebuilt\windows-x86_64\bin\clang++.exe" --target=aarch64-linux-android28 -std=c++17 -O0 -g -Wall -Wextra -Werror -static-libstdc++ -DYR_PLATFORM_ANDROID -I"%ROOT%\src\core" -o "%OUT%\test_debugalert" "%~dp0test_debugalert.cpp" "%ROOT%\src\core\yr_log.cpp" "%ROOT%\src\core\yr_published.cpp" "%ROOT%\src\core\yr_string.cpp" "%ROOT%\src\core\yr_array.cpp" -llog || exit /b 1
echo [debugalert] built %OUT%\test_debugalert
exit /b 0

:web
rem Needs em++ on PATH (run emsdk_env first) and node; stdout is the browser console path.
call em++ -std=c++17 -O0 -Wall -Wextra -Werror -fno-exceptions -DYR_PLATFORM_WEB -pthread -sPROXY_TO_PTHREAD -sPTHREAD_POOL_SIZE=10 -sEXIT_RUNTIME -I"%ROOT%\src\core" -o "%OUT%\test_debugalert.js" "%~dp0test_debugalert.cpp" "%ROOT%\src\core\yr_log.cpp" "%ROOT%\src\core\yr_published.cpp" "%ROOT%\src\core\yr_string.cpp" || exit /b 1
node "%OUT%\test_debugalert.js"
exit /b %ERRORLEVEL%
