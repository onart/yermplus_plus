@echo off
setlocal
rem Effect body (spec-68 FX1a; src/effect/yr_effect.cpp) CPU unit test, no GPU. Calls MSVC directly, separate from the engine targets.
rem   build.bat           MSVC /O2 /MT, NDEBUG off (alerts are counted), logs off; then run
rem   build.bat asan      same with /fsanitize=address

set "ROOT=%~dp0..\..\.."
for %%I in ("%ROOT%") do set "ROOT=%%~fI"
set "MODE=%~1"
if "%MODE%"=="" set "MODE=release"
set "OUT=%ROOT%\build\unit\effect\%MODE%"
if not exist "%OUT%\" mkdir "%OUT%"

rem vcvars once: skip when the caller already ran it.
if defined VCToolsInstallDir goto :have_vc
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`call "%VSWHERE%" -latest -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul 2>nul || exit /b 1
:have_vc

set "YR_TEST=1"
set "FLAGS=/nologo /std:c++17 /utf-8 /W4 /permissive- /EHs-c- /D_HAS_EXCEPTIONS=0 /DYR_NO_LOG /D_CRT_SECURE_NO_WARNINGS /DYR_PLATFORM_WINDOWS /I"%ROOT%\src\core" /I"%ROOT%\externals""
if "%MODE%"=="release" set "FLAGS=%FLAGS% /O2 /MT"
if "%MODE%"=="asan" set "FLAGS=%FLAGS% /O1 /MT /Zi /fsanitize=address"
cl %FLAGS% /MP /Fe:"%OUT%\test_effect.exe" /Fo:"%OUT%\\" /Fd:"%OUT%\\" "%~dp0test_effect.cpp" "%ROOT%\src\effect\yr_effect.cpp" "%ROOT%\src\math\yr_random.cpp" "%ROOT%\src\core\yr_array.cpp" "%ROOT%\src\core\yr_log.cpp" "%ROOT%\src\core\yr_published.cpp" "%ROOT%\src\core\yr_string.cpp" || exit /b 1
"%OUT%\test_effect.exe"
exit /b %ERRORLEVEL%
