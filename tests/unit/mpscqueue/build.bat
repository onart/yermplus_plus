@echo off
setlocal
rem MpscQueue (spec-36 THb) CPU unit test. Calls MSVC directly, separate from the engine targets.
rem   build.bat           release (with bench), then debug (both run)
rem   build.bat release   MSVC /O2 /MT /DNDEBUG, then run
rem   build.bat debug     MSVC /Od /MTd (NDEBUG off, links yr_log), then run
rem   build.bat asan      MSVC /fsanitize=address /DNDEBUG, then run (no bench)
rem   build.bat clang     clang-cl from the VS install /DNDEBUG, then run
rem   build.sh (WSL)      g++ -fsanitize=thread (release and debug, no bench)
rem   env YR_MPSC_NO_BENCH=1 skips the bench, YR_MPSC_SMALL=1 shrinks the stress
rem
rem NOTE: keep this file pure ASCII.

set "ROOT=%~dp0..\..\.."
for %%I in ("%ROOT%") do set "ROOT=%%~fI"
set "MODE=%~1"
if "%MODE%"=="" (
    call "%~f0" release || exit /b 1
    call "%~f0" debug
    exit /b %ERRORLEVEL%
)
set "OUT=%ROOT%\build\unit\mpscqueue\%MODE%"
if not exist "%OUT%\" mkdir "%OUT%"

rem vcvars once: skip when the caller already ran it.
if defined VCToolsInstallDir goto :have_vc
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`call "%VSWHERE%" -latest -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul 2>nul || exit /b 1
:have_vc

set "FLAGS=/nologo /std:c++17 /utf-8 /W4 /WX /permissive- /EHs-c- /D_HAS_EXCEPTIONS=0 /DYR_NO_LOG /D_CRT_SECURE_NO_WARNINGS /I"%ROOT%\src\core""
set "CC=cl"
set "EXTRA="
set "PAR=/MP"
if "%MODE%"=="release" set "FLAGS=%FLAGS% /O2 /MT /DNDEBUG"
if "%MODE%"=="debug" (
    set "FLAGS=%FLAGS% /Od /MTd /Zi /DYR_PLATFORM_WINDOWS"
    set "EXTRA="%ROOT%\src\core\yr_log.cpp" "%ROOT%\src\core\yr_published.cpp" "%ROOT%\src\core\yr_map.cpp" "%ROOT%\src\core\yr_string.cpp""
)
if "%MODE%"=="asan" (
    set "FLAGS=%FLAGS% /O1 /MT /Zi /fsanitize=address /DNDEBUG"
    set "YR_MPSC_NO_BENCH=1"
)
if "%MODE%"=="clang" (
    set "CC=%VCToolsInstallDir%..\..\Llvm\x64\bin\clang-cl.exe"
    set "FLAGS=%FLAGS% /O2 /MT /DNDEBUG"
    set "PAR="
)
"%CC%" %FLAGS% %PAR% /Fe:"%OUT%\test_mpscqueue.exe" /Fo:"%OUT%\\" /Fd:"%OUT%\\" "%~dp0test_mpscqueue.cpp" "%ROOT%\src\core\yr_mutex.cpp" "%ROOT%\src\core\yr_array.cpp" %EXTRA% || exit /b 1
"%OUT%\test_mpscqueue.exe"
exit /b %ERRORLEVEL%
