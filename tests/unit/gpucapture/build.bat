@echo off
setlocal
rem Frame capture module (src/gpucapture, spec-65 FC) unit test: the engine side is faked by the test.
rem   build.bat           MSVC /O2, then run
rem   build.bat asan      MSVC /fsanitize=address, then run
rem   build.bat mut       like release without running; used by a mutation runner with GPUCAPTURE_SRC and MUT_OUT set
rem Set GPUCAPTURE_SRC to take yr_gpucapture.cpp from another directory (mutation copies).

set "ROOT=%~dp0..\..\.."
for %%I in ("%ROOT%") do set "ROOT=%%~fI"
set "MODE=%~1"
if "%MODE%"=="" set "MODE=release"
set "OUT=%ROOT%\build\unit\gpucapture\%MODE%"
if "%GPUCAPTURE_SRC%"=="" set "GPUCAPTURE_SRC=%ROOT%\src\gpucapture"
if not "%MUT_OUT%"=="" set "OUT=%MUT_OUT%"
if not exist "%OUT%\" mkdir "%OUT%"

if defined VCToolsInstallDir goto :have_vc
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`call "%VSWHERE%" -latest -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul 2>nul || exit /b 1
:have_vc

set "FLAGS=/nologo /std:c++17 /utf-8 /W4 /WX /permissive- /EHs-c- /D_HAS_EXCEPTIONS=0 /DYR_NO_LOG /D_CRT_SECURE_NO_WARNINGS /DYR_PLATFORM_WINDOWS /I"%GPUCAPTURE_SRC%" /I"%ROOT%\src\core""
if "%MODE%"=="release" set "FLAGS=%FLAGS% /O2 /MT"
if "%MODE%"=="mut" set "FLAGS=%FLAGS% /O2 /MT"
if "%MODE%"=="asan" set "FLAGS=%FLAGS% /O1 /MT /Zi /fsanitize=address"
cl %FLAGS% /Fe:"%OUT%\test_gpucapture.exe" /Fo:"%OUT%\\" /Fd:"%OUT%\\" "%~dp0test_gpucapture.cpp" "%GPUCAPTURE_SRC%\yr_gpucapture.cpp" "%ROOT%\src\core\yr_json.cpp" "%ROOT%\src\core\yr_string.cpp" "%ROOT%\src\core\yr_array.cpp" "%ROOT%\src\core\yr_hash_map.cpp" "%ROOT%\src\core\yr_log.cpp" "%ROOT%\src\core\yr_published.cpp" || exit /b 1
if "%MODE%"=="mut" exit /b 0
"%OUT%\test_gpucapture.exe" "%OUT%"
exit /b %ERRORLEVEL%
