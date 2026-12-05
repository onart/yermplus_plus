@echo off
setlocal
rem DEBUG_PARAM node (STRUCTURE.txt, spec-11 M1) CPU unit test: Debug Parameter table. Calls MSVC directly.
rem   build.bat off       MSVC /O2 /MT with /DYR_DEBUG_PARAM=0 (switch-off build: inline stubs), then run
rem   build.bat           MSVC /O2 /MT, then run
rem   build.bat asan      MSVC /fsanitize=address, then run
rem   build.bat clang     clang-cl from the VS install, then run
rem /wd4100: yr_update.cpp leaves a parameter unused when YR_NO_LOG empties the alert text.

set "ROOT=%~dp0..\..\.."
for %%I in ("%ROOT%") do set "ROOT=%%~fI"
set "MODE=%~1"
if "%MODE%"=="" set "MODE=release"
set "OUT=%ROOT%\build\unit\debugparam\%MODE%"
if not exist "%OUT%\" mkdir "%OUT%"

rem vcvars once: skip when the caller already ran it.
if defined VCToolsInstallDir goto :have_vc
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`call "%VSWHERE%" -latest -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul 2>nul || exit /b 1
:have_vc

set "FLAGS=/nologo /std:c++17 /utf-8 /W4 /WX /permissive- /EHs-c- /D_HAS_EXCEPTIONS=0 /DYR_NO_LOG /D_CRT_SECURE_NO_WARNINGS /wd4324 /wd4100 /I"%ROOT%\src\core""
set "CC=cl"
if "%MODE%"=="release" set "FLAGS=%FLAGS% /O2 /MT"
if "%MODE%"=="off" set "FLAGS=%FLAGS% /O2 /MT /DYR_DEBUG_PARAM=0"
if "%MODE%"=="asan" set "FLAGS=%FLAGS% /O1 /MT /Zi /fsanitize=address"
if "%MODE%"=="clang" (
    set "CC=%VCToolsInstallDir%..\..\Llvm\x64\bin\clang-cl.exe"
    set "FLAGS=%FLAGS% /O2 /MT"
)
"%CC%" %FLAGS% /Fe:"%OUT%\test_debugparam.exe" /Fo:"%OUT%\\" /Fd:"%OUT%\\" "%~dp0test_debugparam.cpp" "%ROOT%\src\core\yr_debug_param.cpp" "%ROOT%\src\core\yr_path.cpp" "%ROOT%\src\core\yr_string.cpp" "%ROOT%\src\core\yr_array.cpp" "%ROOT%\src\core\yr_map.cpp" "%ROOT%\src\core\yr_ticket_vector.cpp" "%ROOT%\src\core\yr_update.cpp" "%ROOT%\src\core\yr_frame_stats.cpp" "%ROOT%\src\core\yr_time.cpp" "%ROOT%\src\core\yr_system.cpp" "%ROOT%\src\core\yr_log.cpp" "%ROOT%\src\core\yr_published.cpp" || exit /b 1
"%OUT%\test_debugparam.exe"
exit /b %ERRORLEVEL%
