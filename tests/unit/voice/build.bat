@echo off
setlocal
rem Voice synthesizer (spec-67 VW1) CPU unit test. Calls MSVC directly, separate from the engine targets.
rem   build.bat           check build: /O2, NDEBUG off, logs off; then run
rem   build.bat asan      same as check with /fsanitize=address
rem   build.bat mut       like check without running; used by the mutation runner with VW_SRC set
rem Set VW_SRC to take src\voice from another directory (mutation copies; it needs sibling core\ and math\), VW_OUT for the output folder.

set "ROOT=%~dp0..\..\.."
for %%I in ("%ROOT%") do set "ROOT=%%~fI"
set "MODE=%~1"
if "%MODE%"=="" set "MODE=check"
set "OUT=%ROOT%\build\unit\voice\%MODE%"
if not "%VW_OUT%"=="" set "OUT=%VW_OUT%"
if "%VW_SRC%"=="" set "VW_SRC=%ROOT%\src\voice"
if not exist "%OUT%\" mkdir "%OUT%"

rem vcvars once: skip when the caller already ran it (mutation runner).
if defined VCToolsInstallDir goto :have_vc
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`call "%VSWHERE%" -latest -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul 2>nul || exit /b 1
:have_vc

set "FLAGS=/nologo /std:c++17 /utf-8 /W4 /permissive- /EHs-c- /D_HAS_EXCEPTIONS=0 /DYR_PLATFORM_WINDOWS /D_CRT_SECURE_NO_WARNINGS /DYR_NO_LOG /I"%VW_SRC%""
set "SRCS="%~dp0test_voice.cpp" "%VW_SRC%\yr_phoneme.cpp" "%VW_SRC%\yr_speech_synth.cpp" "%ROOT%\src\math\yr_random.cpp" "%ROOT%\src\core\yr_log.cpp" "%ROOT%\src\core\yr_published.cpp" "%ROOT%\src\core\yr_array.cpp" "%ROOT%\src\core\yr_string.cpp""
if "%MODE%"=="check" set "FLAGS=%FLAGS% /O2 /MT"
if "%MODE%"=="mut" set "FLAGS=%FLAGS% /O2 /MT"
if "%MODE%"=="asan" set "FLAGS=%FLAGS% /O1 /MT /Zi /fsanitize=address"

cl %FLAGS% /MP /Fe:"%OUT%\test_voice.exe" /Fo:"%OUT%\\" /Fd:"%OUT%\\" %SRCS% || exit /b 1
if "%MODE%"=="mut" exit /b 0
"%OUT%\test_voice.exe"
exit /b %ERRORLEVEL%
