@echo off
setlocal
rem yr_log (src/core/yr_log.h / .cpp) CPU unit test: OStringStream formatting, argument folding (toString / compose),
rem LOGHERE / LOGWITH / LOGRAW / YR_LOG / LOGWARN / LOGERROR through a log sink, YR_DEBUG_ALERT counting (no dialog).
rem Calls MSVC directly, separate from the engine targets. Logs ON (no YR_NO_LOG), NDEBUG off so alerts are live.
rem   build.bat           MSVC /O2 /MT, then run
rem   build.bat asan      MSVC /fsanitize=address, then run
rem   build.bat clang     clang-cl from the VS install, then run
rem Run without a debugger: with one attached every alert breaks (the alert part is then skipped).
rem
rem NOTE: keep this file pure ASCII.

set "ROOT=%~dp0..\..\.."
for %%I in ("%ROOT%") do set "ROOT=%%~fI"
set "MODE=%~1"
if "%MODE%"=="" set "MODE=release"
set "OUT=%ROOT%\build\unit\log\%MODE%"
if not exist "%OUT%\" mkdir "%OUT%"

rem vcvars once: skip when the caller already ran it.
if defined VCToolsInstallDir goto :have_vc
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`call "%VSWHERE%" -latest -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul 2>nul || exit /b 1
:have_vc

set "FLAGS=/nologo /std:c++17 /utf-8 /W4 /WX /permissive- /EHs-c- /D_HAS_EXCEPTIONS=0 /D_CRT_SECURE_NO_WARNINGS /DYR_PLATFORM_WINDOWS /wd4324 /I"%ROOT%\src\core""
set "CC=cl"
set "MP=/MP"
if "%MODE%"=="release" set "FLAGS=%FLAGS% /O2 /MT"
if "%MODE%"=="asan" set "FLAGS=%FLAGS% /O1 /MT /Zi /fsanitize=address"
if "%MODE%"=="clang" (
    set "CC=%VCToolsInstallDir%..\..\Llvm\x64\bin\clang-cl.exe"
    set "FLAGS=%FLAGS% /O2 /MT"
    set "MP="
)
"%CC%" %FLAGS% %MP% /Fe:"%OUT%\test_log.exe" /Fo:"%OUT%\\" /Fd:"%OUT%\\" "%~dp0test_log.cpp" "%ROOT%\src\core\yr_log.cpp" "%ROOT%\src\core\yr_published.cpp" "%ROOT%\src\core\yr_array.cpp" "%ROOT%\src\core\yr_string.cpp" || exit /b 1
"%OUT%\test_log.exe"
exit /b %ERRORLEVEL%
