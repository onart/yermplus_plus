@echo off
setlocal
rem 2D height lighting HLa (spec-32) CPU unit test: light tile lists (src/scene/yr_light2d_tiles.cpp) and the height margin
rem offset (inline in yr_scene.h). No GPU. Calls MSVC directly, separate from the engine targets.
rem   build.bat           MSVC /O2 /MT, then run
rem   build.bat asan      MSVC /fsanitize=address, then run

set "ROOT=%~dp0..\..\.."
for %%I in ("%ROOT%") do set "ROOT=%%~fI"
set "MODE=%~1"
if "%MODE%"=="" set "MODE=release"
set "OUT=%ROOT%\build\unit\hl_tiles\%MODE%"
if not exist "%OUT%\" mkdir "%OUT%"

rem vcvars once: skip when the caller already ran it.
if defined VCToolsInstallDir goto :have_vc
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`call "%VSWHERE%" -latest -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul 2>nul || exit /b 1
:have_vc

rem The scene headers need a backend macro (clip convention); D3D11 is arbitrary (same as unit/stage).
set "FLAGS=/nologo /std:c++17 /utf-8 /W4 /permissive- /EHs-c- /D_HAS_EXCEPTIONS=0 /DYR_NO_LOG /D_CRT_SECURE_NO_WARNINGS /DYR_PLATFORM_WINDOWS /DYR_USE_D3D11 /I"%ROOT%\externals""
if "%MODE%"=="release" set "FLAGS=%FLAGS% /O2 /MT"
if "%MODE%"=="asan" set "FLAGS=%FLAGS% /O1 /MT /Zi /fsanitize=address"

cl %FLAGS% /Fe:"%OUT%\test_hl_tiles.exe" /Fo:"%OUT%\\" /Fd:"%OUT%\\" "%~dp0test_hl_tiles.cpp" "%ROOT%\src\scene\yr_light2d_tiles.cpp" "%ROOT%\src\core\yr_array.cpp" "%ROOT%\src\core\yr_log.cpp" "%ROOT%\src\core\yr_published.cpp" "%ROOT%\src\core\yr_string.cpp" || exit /b 1
"%OUT%\test_hl_tiles.exe"
exit /b %ERRORLEVEL%
