@echo off
setlocal
rem Behavior tree (spec-40 W1/W2a, src/core/yr_behavior.cpp) CPU unit test, no GPU. Calls MSVC directly, separate from the engine targets.
rem   build.bat           check build: /O2, NDEBUG off (alerts log and go on), logs off; then run
rem   build.bat asan      same as check with /fsanitize=address
rem   build.bat clang     clang-cl from the VS install, then run
rem   build.bat mut       like check without running; used by the mutation runner with BW_SRC set
rem   build.bat bench     /O2 /DNDEBUG, then run "test_behavior bench" (tick and transition cost, 10k and 100k entities)
rem Set BW_SRC to take yr_behavior.cpp from another directory (mutation copies), BW_OUT for the output folder.
rem Engine core objects (generic_update and its dependencies, math yr_random for Rng) are built once per mode into deps\.

set "ROOT=%~dp0..\..\.."
for %%I in ("%ROOT%") do set "ROOT=%%~fI"
set "MODE=%~1"
if "%MODE%"=="" set "MODE=check"
set "OUT=%ROOT%\build\unit\behavior\%MODE%"
if not "%BW_OUT%"=="" set "OUT=%BW_OUT%"
if "%BW_SRC%"=="" set "BW_SRC=%ROOT%\src\core"
set "DEPS=%ROOT%\build\unit\behavior\deps_%MODE%"
if "%MODE%"=="mut" set "DEPS=%ROOT%\build\unit\behavior\deps_check"
if not exist "%OUT%\" mkdir "%OUT%"

rem vcvars once: skip when the caller already ran it (mutation runner).
if defined VCToolsInstallDir goto :have_vc
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`call "%VSWHERE%" -latest -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul 2>nul || exit /b 1
:have_vc

set "FLAGS=/nologo /std:c++17 /utf-8 /W4 /permissive- /EHs-c- /D_HAS_EXCEPTIONS=0 /DYR_PLATFORM_WINDOWS /D_CRT_SECURE_NO_WARNINGS /DYR_NO_LOG /I"%ROOT%\src\core" /I"%ROOT%\externals""
set "CC=cl"
if "%MODE%"=="check" set "FLAGS=%FLAGS% /O2 /MT"
if "%MODE%"=="mut" set "FLAGS=%FLAGS% /O2 /MT"
if "%MODE%"=="bench" set "FLAGS=%FLAGS% /O2 /MT /DNDEBUG"
if "%MODE%"=="asan" set "FLAGS=%FLAGS% /O1 /MT /Zi /fsanitize=address"
if "%MODE%"=="clang" (
    set "CC=%VCToolsInstallDir%..\..\Llvm\x64\bin\clang-cl.exe"
    set "FLAGS=%FLAGS% /O2 /MT"
)

if exist "%DEPS%\yr_random.obj" goto :have_deps
if not exist "%DEPS%\" mkdir "%DEPS%"
"%CC%" %FLAGS% /MP /c /Fo:"%DEPS%\\" /Fd:"%DEPS%\\" "%ROOT%\src\core\yr_generic_update.cpp" "%ROOT%\src\core\yr_update.cpp" "%ROOT%\src\core\yr_frame_stats.cpp" "%ROOT%\src\core\yr_system.cpp" "%ROOT%\src\core\yr_time.cpp" "%ROOT%\src\core\yr_mutex.cpp" "%ROOT%\src\core\yr_log.cpp" "%ROOT%\src\core\yr_published.cpp" "%ROOT%\src\core\yr_array.cpp" "%ROOT%\src\core\yr_string.cpp" "%ROOT%\src\core\yr_hash_map.cpp" "%ROOT%\src\core\yr_map.cpp" "%ROOT%\src\core\yr_deque.cpp" "%ROOT%\src\math\yr_random.cpp" || exit /b 1
:have_deps

"%CC%" %FLAGS% /Fe:"%OUT%\test_behavior.exe" /Fo:"%OUT%\\" /Fd:"%OUT%\\" "%~dp0test_behavior.cpp" "%BW_SRC%\yr_behavior.cpp" "%DEPS%\*.obj" || exit /b 1
if "%MODE%"=="mut" exit /b 0
if "%MODE%"=="bench" (
    "%OUT%\test_behavior.exe" bench
    exit /b %ERRORLEVEL%
)
"%OUT%\test_behavior.exe"
exit /b %ERRORLEVEL%
