@echo off
setlocal
rem Synthetic input (spec-42 IG-0, src/platform/yr_input.cpp) CPU unit test, no window. Calls MSVC directly, separate from the engine targets.
rem   build.bat           check build: /O2, NDEBUG off (alerts log and go on), logs off; then run
rem   build.bat asan      same as check with /fsanitize=address
rem   build.bat clang     clang-cl from the VS install, then run
rem   build.bat mut       like check without running; used by the mutation runner with IG_SRC set
rem Set IG_SRC to take yr_input.cpp from another directory (mutation copies; its includes resolve through /I src\platform), IG_OUT for the output folder.
rem Engine core objects are built once per mode into deps\.

set "ROOT=%~dp0..\..\.."
for %%I in ("%ROOT%") do set "ROOT=%%~fI"
set "MODE=%~1"
if "%MODE%"=="" set "MODE=check"
set "OUT=%ROOT%\build\unit\inputgen\%MODE%"
if not "%IG_OUT%"=="" set "OUT=%IG_OUT%"
if "%IG_SRC%"=="" set "IG_SRC=%ROOT%\src\platform"
set "DEPS=%ROOT%\build\unit\inputgen\deps_%MODE%"
if "%MODE%"=="mut" set "DEPS=%ROOT%\build\unit\inputgen\deps_check"
if not exist "%OUT%\" mkdir "%OUT%"

rem vcvars once: skip when the caller already ran it (mutation runner).
if defined VCToolsInstallDir goto :have_vc
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`call "%VSWHERE%" -latest -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul 2>nul || exit /b 1
:have_vc

set "FLAGS=/nologo /std:c++17 /utf-8 /W4 /permissive- /EHs-c- /D_HAS_EXCEPTIONS=0 /DYR_PLATFORM_WINDOWS /DYR_INTERNAL /D_CRT_SECURE_NO_WARNINGS /DYR_NO_LOG /I"%ROOT%\src\platform" /I"%ROOT%\src\core" /I"%ROOT%\externals""
set "CC=cl"
if "%MODE%"=="check" set "FLAGS=%FLAGS% /O2 /MT"
if "%MODE%"=="mut" set "FLAGS=%FLAGS% /O2 /MT"
if "%MODE%"=="asan" set "FLAGS=%FLAGS% /O1 /MT /Zi /fsanitize=address"
if "%MODE%"=="clang" (
    set "CC=%VCToolsInstallDir%..\..\Llvm\x64\bin\clang-cl.exe"
    set "FLAGS=%FLAGS% /O2 /MT"
)

if exist "%DEPS%\yr_array.obj" goto :have_deps
if not exist "%DEPS%\" mkdir "%DEPS%"
"%CC%" %FLAGS% /MP /c /Fo:"%DEPS%\\" /Fd:"%DEPS%\\" "%ROOT%\src\core\yr_log.cpp" "%ROOT%\src\core\yr_published.cpp" "%ROOT%\src\core\yr_array.cpp" "%ROOT%\src\core\yr_string.cpp" "%ROOT%\src\core\yr_ticket_vector.cpp" "%ROOT%\src\core\yr_update.cpp" "%ROOT%\src\core\yr_frame_stats.cpp" "%ROOT%\src\core\yr_system.cpp" "%ROOT%\src\core\yr_time.cpp" || exit /b 1
:have_deps

"%CC%" %FLAGS% /Fe:"%OUT%\test_inputgen.exe" /Fo:"%OUT%\\" /Fd:"%OUT%\\" "%~dp0test_inputgen.cpp" "%IG_SRC%\yr_input.cpp" "%DEPS%\*.obj" || exit /b 1
if "%MODE%"=="mut" exit /b 0
"%OUT%\test_inputgen.exe"
exit /b %ERRORLEVEL%
