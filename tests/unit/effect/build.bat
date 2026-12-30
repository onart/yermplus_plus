@echo off
setlocal
rem Effect body (spec-68 FX1a; src/effect/yr_effect.cpp) and JSON asset (FX1c) CPU unit tests, no GPU. Calls MSVC directly, separate from the engine targets.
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
cl %FLAGS% /MP /Fe:"%OUT%\test_effect.exe" /Fo:"%OUT%\\" /Fd:"%OUT%\\" "%~dp0test_effect.cpp" "%ROOT%\src\effect\yr_effect.cpp" "%ROOT%\src\scene\yr_timeline.cpp" "%ROOT%\src\math\yr_random.cpp" "%ROOT%\src\core\yr_array.cpp" "%ROOT%\src\core\yr_log.cpp" "%ROOT%\src\core\yr_published.cpp" "%ROOT%\src\core\yr_string.cpp" || exit /b 1
"%OUT%\test_effect.exe" || exit /b 1
rem FX1c: signals and the JSON asset (yr_effect_asset.cpp); sheets are attached by hand (no pack).
if not exist "%OUT%\asset\" mkdir "%OUT%\asset"
cl %FLAGS% /wd4324 /DYR_EFFECT /MP /Fe:"%OUT%\test_effect_asset.exe" /Fo:"%OUT%\asset\\" /Fd:"%OUT%\asset\\" "%~dp0test_effect_asset.cpp" "%ROOT%\src\effect\yr_effect.cpp" "%ROOT%\src\scene\yr_timeline.cpp" "%ROOT%\src\effect\yr_effect_asset.cpp" "%ROOT%\src\scene\yr_sprite_sheet.cpp" "%ROOT%\src\math\yr_random.cpp" "%ROOT%\src\core\yr_json.cpp" "%ROOT%\src\core\yr_hash_map.cpp" "%ROOT%\src\core\yr_array.cpp" "%ROOT%\src\core\yr_log.cpp" "%ROOT%\src\core\yr_published.cpp" "%ROOT%\src\core\yr_string.cpp" || exit /b 1
"%OUT%\test_effect_asset.exe" || exit /b 1
rem The same file without YR_EFFECT (module option off): the asset is refused with NOT_BUILT.
if not exist "%OUT%\off\" mkdir "%OUT%\off"
cl %FLAGS% /MP /Fe:"%OUT%\test_effect_off.exe" /Fo:"%OUT%\off\\" /Fd:"%OUT%\off\\" "%~dp0test_effect_asset.cpp" "%ROOT%\src\effect\yr_effect_asset.cpp" "%ROOT%\src\core\yr_hash_map.cpp" "%ROOT%\src\core\yr_array.cpp" "%ROOT%\src\core\yr_log.cpp" "%ROOT%\src\core\yr_published.cpp" "%ROOT%\src\core\yr_string.cpp" || exit /b 1
"%OUT%\test_effect_off.exe"
exit /b %ERRORLEVEL%
