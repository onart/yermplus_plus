@echo off
setlocal
rem Input recording and replay (spec-42 IG-1: src/platform/yr_input.cpp, yr_input_record.cpp, src/scene/yr_input_replay.cpp on yr_timeline.cpp) CPU unit test, no window. Calls MSVC directly, separate from the engine targets.
rem   build.bat           check build: /O2, NDEBUG off (alerts log and go on), logs off; then run
rem   build.bat asan      same as check with /fsanitize=address
rem   build.bat clang     clang-cl from the VS install, then run
rem   build.bat mut       like check without running; used by the mutation runner
rem IR_INPUT, IR_RECORD, IR_REPLAY replace yr_input.cpp, yr_input_record.cpp, yr_input_replay.cpp with copies (mutation; their includes resolve
rem through /I src\platform and src\scene), IR_OUT for the output folder.
rem Engine core objects are built once per mode into deps\.

set "ROOT=%~dp0..\..\.."
for %%I in ("%ROOT%") do set "ROOT=%%~fI"
set "MODE=%~1"
if "%MODE%"=="" set "MODE=check"
set "OUT=%ROOT%\build\unit\inputreplay\%MODE%"
if not "%IR_OUT%"=="" set "OUT=%IR_OUT%"
if "%IR_INPUT%"=="" set "IR_INPUT=%ROOT%\src\platform\yr_input.cpp"
if "%IR_RECORD%"=="" set "IR_RECORD=%ROOT%\src\platform\yr_input_record.cpp"
if "%IR_REPLAY%"=="" set "IR_REPLAY=%ROOT%\src\scene\yr_input_replay.cpp"
set "DEPS=%ROOT%\build\unit\inputreplay\deps_%MODE%"
if "%MODE%"=="mut" set "DEPS=%ROOT%\build\unit\inputreplay\deps_check"
if not exist "%OUT%\" mkdir "%OUT%"

rem vcvars once: skip when the caller already ran it (mutation runner).
if defined VCToolsInstallDir goto :have_vc
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`call "%VSWHERE%" -latest -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul 2>nul || exit /b 1
:have_vc

set "FLAGS=/nologo /std:c++17 /utf-8 /W4 /permissive- /EHs-c- /D_HAS_EXCEPTIONS=0 /DYR_PLATFORM_WINDOWS /DYR_INTERNAL /D_CRT_SECURE_NO_WARNINGS /DYR_NO_LOG /I"%ROOT%\src\platform" /I"%ROOT%\src\scene" /I"%ROOT%\src\core" /I"%ROOT%\externals""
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
"%CC%" %FLAGS% /MP /c /Fo:"%DEPS%\\" /Fd:"%DEPS%\\" "%ROOT%\src\core\yr_log.cpp" "%ROOT%\src\core\yr_published.cpp" "%ROOT%\src\core\yr_array.cpp" "%ROOT%\src\core\yr_string.cpp" "%ROOT%\src\core\yr_ticket_vector.cpp" "%ROOT%\src\core\yr_update.cpp" "%ROOT%\src\core\yr_frame_stats.cpp" "%ROOT%\src\core\yr_system.cpp" "%ROOT%\src\core\yr_time.cpp" "%ROOT%\src\scene\yr_timeline.cpp" || exit /b 1
:have_deps

"%CC%" %FLAGS% /Fe:"%OUT%\test_inputreplay.exe" /Fo:"%OUT%\\" /Fd:"%OUT%\\" "%~dp0test_inputreplay.cpp" "%IR_INPUT%" "%IR_RECORD%" "%IR_REPLAY%" "%DEPS%\*.obj" || exit /b 1
if "%MODE%"=="mut" exit /b 0
"%OUT%\test_inputreplay.exe"
exit /b %ERRORLEVEL%
