@echo off
setlocal
rem ECS update profile (spec-45 V, src/core/yr_update_profile.* and the records in yr_generic_update.cpp) CPU unit test, no GPU.
rem   build.bat           check build: /O2, NDEBUG off (profile on by YR_UPDATE_PROFILE AUTO), logs on (the test hooks the log sink); then run
rem   build.bat asan      same as check with /fsanitize=address
rem   build.bat off       /DYR_UPDATE_PROFILE=0: the query says BUILD_OFF; then run
rem   build.bat mut       like check without running; used by the mutation runner with VP_SRC set
rem   build.bat bench     /O2 /DNDEBUG /DYR_UPDATE_PROFILE=1, then run "test_updateprofile bench" (on/off cost: 256 tiny Managers, one Manager of 100k)
rem Set VP_SRC to take yr_update_profile.cpp and yr_generic_update.cpp from another directory (mutation copies), VP_OUT for the output folder.
rem Other engine core objects are built once per mode into deps\.

set "ROOT=%~dp0..\..\.."
for %%I in ("%ROOT%") do set "ROOT=%%~fI"
set "MODE=%~1"
if "%MODE%"=="" set "MODE=check"
set "OUT=%ROOT%\build\unit\updateprofile\%MODE%"
if not "%VP_OUT%"=="" set "OUT=%VP_OUT%"
if "%VP_SRC%"=="" set "VP_SRC=%ROOT%\src\core"
set "DEPS=%ROOT%\build\unit\updateprofile\deps_%MODE%"
if "%MODE%"=="mut" set "DEPS=%ROOT%\build\unit\updateprofile\deps_check"
if not exist "%OUT%\" mkdir "%OUT%"

rem vcvars once: skip when the caller already ran it (mutation runner).
if defined VCToolsInstallDir goto :have_vc
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`call "%VSWHERE%" -latest -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul 2>nul || exit /b 1
:have_vc

set "FLAGS=/nologo /std:c++17 /utf-8 /W4 /WX /bigobj /permissive- /EHs-c- /D_HAS_EXCEPTIONS=0 /DYR_PLATFORM_WINDOWS /D_CRT_SECURE_NO_WARNINGS /I"%VP_SRC%" /I"%ROOT%\src\core" /I"%ROOT%\externals""
if "%MODE%"=="check" set "FLAGS=%FLAGS% /O2 /MT"
if "%MODE%"=="mut" set "FLAGS=%FLAGS% /O2 /MT"
if "%MODE%"=="off" set "FLAGS=%FLAGS% /O2 /MT /DYR_UPDATE_PROFILE=0"
if "%MODE%"=="bench" set "FLAGS=%FLAGS% /O2 /MT /DNDEBUG /DYR_UPDATE_PROFILE=1"
if "%MODE%"=="asan" set "FLAGS=%FLAGS% /O1 /MT /Zi /fsanitize=address"

if exist "%DEPS%\yr_update.obj" goto :have_deps
if not exist "%DEPS%\" mkdir "%DEPS%"
cl %FLAGS% /MP /c /Fo:"%DEPS%\\" /Fd:"%DEPS%\\" "%ROOT%\src\core\yr_update.cpp" "%ROOT%\src\core\yr_frame_stats.cpp" "%ROOT%\src\core\yr_system.cpp" "%ROOT%\src\core\yr_time.cpp" "%ROOT%\src\core\yr_mutex.cpp" "%ROOT%\src\core\yr_log.cpp" "%ROOT%\src\core\yr_published.cpp" "%ROOT%\src\core\yr_array.cpp" "%ROOT%\src\core\yr_string.cpp" "%ROOT%\src\core\yr_hash_map.cpp" "%ROOT%\src\core\yr_map.cpp" "%ROOT%\src\core\yr_deque.cpp" || exit /b 1
:have_deps

cl %FLAGS% /Fe:"%OUT%\test_updateprofile.exe" /Fo:"%OUT%\\" /Fd:"%OUT%\\" "%~dp0test_updateprofile.cpp" "%VP_SRC%\yr_update_profile.cpp" "%VP_SRC%\yr_generic_update.cpp" "%DEPS%\*.obj" || exit /b 1
if "%MODE%"=="mut" exit /b 0
if "%MODE%"=="bench" (
    "%OUT%\test_updateprofile.exe" bench
    exit /b %ERRORLEVEL%
)
"%OUT%\test_updateprofile.exe"
exit /b %ERRORLEVEL%
