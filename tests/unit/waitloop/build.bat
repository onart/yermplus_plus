@echo off
setlocal
rem Wait loop (spec-49 EL) CPU unit test, no window: Updator idle credit and nextDue, wake reasons and FrameHold,
rem FrameWindow idle time, WakeSignal (another thread wakes it, timeout accuracy). Built with YR_WAIT_LOOP.
rem Calls MSVC directly, separate from the engine targets.
rem   build.bat           check build: /O2, NDEBUG off, logs off; then run
rem   build.bat asan      same as check with /fsanitize=address
rem   build.bat mut       like check without running; used by the mutation runner with WL_SRC set
rem /wd4100: yr_update.cpp leaves a parameter unused when YR_NO_LOG empties the alert text.
rem Set WL_SRC to take yr_update.cpp from another directory (mutation copies), WL_OUT for the output folder.

set "ROOT=%~dp0..\..\.."
for %%I in ("%ROOT%") do set "ROOT=%%~fI"
set "MODE=%~1"
if "%MODE%"=="" set "MODE=check"
set "OUT=%ROOT%\build\unit\waitloop\%MODE%"
if not "%WL_OUT%"=="" set "OUT=%WL_OUT%"
if "%WL_SRC%"=="" set "WL_SRC=%ROOT%\src\core"
set "DEPS=%ROOT%\build\unit\waitloop\deps_%MODE%"
if "%MODE%"=="mut" set "DEPS=%ROOT%\build\unit\waitloop\deps_check"
if not exist "%OUT%\" mkdir "%OUT%"

rem vcvars once: skip when the caller already ran it (mutation runner).
if defined VCToolsInstallDir goto :have_vc
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`call "%VSWHERE%" -latest -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul 2>nul || exit /b 1
:have_vc

set "FLAGS=/nologo /std:c++17 /utf-8 /W4 /permissive- /EHs-c- /D_HAS_EXCEPTIONS=0 /DYR_PLATFORM_WINDOWS /DYR_WAIT_LOOP /D_CRT_SECURE_NO_WARNINGS /DYR_NO_LOG /wd4100 /I"%ROOT%\src\core" /I"%ROOT%\externals""
if "%MODE%"=="check" set "FLAGS=%FLAGS% /O2 /MT"
if "%MODE%"=="mut" set "FLAGS=%FLAGS% /O2 /MT"
if "%MODE%"=="asan" set "FLAGS=%FLAGS% /O1 /MT /Zi /fsanitize=address"

rem Dependencies are rebuilt every time (a handful of files): a cached object would hide a change in them.
if not exist "%DEPS%\" mkdir "%DEPS%"
cl %FLAGS% /MP /c /Fo:"%DEPS%\\" /Fd:"%DEPS%\\" "%ROOT%\src\core\yr_frame_stats.cpp" "%ROOT%\src\core\yr_system.cpp" "%ROOT%\src\core\yr_wake_signal.cpp" "%ROOT%\src\core\yr_time.cpp" "%ROOT%\src\core\yr_mutex.cpp" "%ROOT%\src\core\yr_log.cpp" "%ROOT%\src\core\yr_published.cpp" "%ROOT%\src\core\yr_array.cpp" "%ROOT%\src\core\yr_string.cpp" || exit /b 1

cl %FLAGS% /Fe:"%OUT%\test_waitloop.exe" /Fo:"%OUT%\\" /Fd:"%OUT%\\" "%~dp0test_waitloop.cpp" "%WL_SRC%\yr_update.cpp" "%DEPS%\*.obj" || exit /b 1
if "%MODE%"=="mut" exit /b 0
"%OUT%\test_waitloop.exe"
exit /b %ERRORLEVEL%
