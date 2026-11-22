@echo off
setlocal
rem GPU profile module common code (src/gpuprofile, spec-29 GT) unit test: a fake backend and a fake clock.
rem   build.bat           MSVC /O2, then run
rem   build.bat asan      MSVC /fsanitize=address, then run
rem   build.bat mut       like release without running; used by a mutation runner with GPUPROFILE_SRC and MUT_OUT set
rem Set GPUPROFILE_SRC to take yr_gpuprofile.cpp from another directory (mutation copies).

set "ROOT=%~dp0..\..\.."
for %%I in ("%ROOT%") do set "ROOT=%%~fI"
set "MODE=%~1"
if "%MODE%"=="" set "MODE=release"
set "OUT=%ROOT%\build\unit\gpuprofile\%MODE%"
if "%GPUPROFILE_SRC%"=="" set "GPUPROFILE_SRC=%ROOT%\src\gpuprofile"
if not "%MUT_OUT%"=="" set "OUT=%MUT_OUT%"
if not exist "%OUT%\" mkdir "%OUT%"

if defined VCToolsInstallDir goto :have_vc
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`call "%VSWHERE%" -latest -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul 2>nul || exit /b 1
:have_vc

set "FLAGS=/nologo /std:c++17 /utf-8 /W4 /WX /permissive- /EHs-c- /D_HAS_EXCEPTIONS=0 /I"%GPUPROFILE_SRC%" /I"%ROOT%\src\core""
if "%MODE%"=="release" set "FLAGS=%FLAGS% /O2 /MT"
if "%MODE%"=="mut" set "FLAGS=%FLAGS% /O2 /MT"
if "%MODE%"=="asan" set "FLAGS=%FLAGS% /O1 /MT /Zi /fsanitize=address"
cl %FLAGS% /Fe:"%OUT%\test_gpuprofile.exe" /Fo:"%OUT%\\" /Fd:"%OUT%\\" "%~dp0test_gpuprofile.cpp" "%GPUPROFILE_SRC%\yr_gpuprofile.cpp" || exit /b 1
if "%MODE%"=="mut" exit /b 0
"%OUT%\test_gpuprofile.exe"
exit /b %ERRORLEVEL%
