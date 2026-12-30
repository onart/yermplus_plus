@echo off
setlocal
rem Hair style asset (spec-33 H3g, src/physvis/yr_hair_style_asset.cpp) CPU unit test, no GPU. Calls MSVC directly, separate from the engine targets.
rem   build.bat           MSVC /O2 /MT, then run
rem   build.bat asan      MSVC /fsanitize=address, then run
rem   build.bat clang     clang-cl from the VS install, then run

set "ROOT=%~dp0..\..\.."
for %%I in ("%ROOT%") do set "ROOT=%%~fI"
set "MODE=%~1"
if "%MODE%"=="" set "MODE=release"
set "OUT=%ROOT%\build\unit\hairstyle\%MODE%"
if not exist "%OUT%\" mkdir "%OUT%"

rem vcvars once: skip when the caller already ran it.
if defined VCToolsInstallDir goto :have_vc
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`call "%VSWHERE%" -latest -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul 2>nul || exit /b 1
:have_vc

set "FLAGS=/nologo /std:c++17 /utf-8 /W4 /permissive- /EHs-c- /D_HAS_EXCEPTIONS=0 /DYR_NO_LOG /D_CRT_SECURE_NO_WARNINGS /DYR_PLATFORM_WINDOWS /I"%ROOT%\src\core" /I"%ROOT%\externals""
set "CC=cl"
if "%MODE%"=="release" set "FLAGS=%FLAGS% /O2 /MT"
if "%MODE%"=="asan" set "FLAGS=%FLAGS% /O1 /MT /Zi /fsanitize=address"
if "%MODE%"=="clang" (
    set "CC=%VCToolsInstallDir%..\..\Llvm\x64\bin\clang-cl.exe"
    set "FLAGS=%FLAGS% /O2 /MT"
)
"%CC%" %FLAGS% /DYR_HAIR /Fe:"%OUT%\test_hair_style.exe" /Fo:"%OUT%\\" /Fd:"%OUT%\\" "%~dp0test_hair_style.cpp" "%ROOT%\src\physvis\yr_hair_style_asset.cpp" "%ROOT%\src\physvis\yr_hair_groom.cpp" "%ROOT%\src\core\yr_json.cpp" "%ROOT%\src\core\yr_array.cpp" "%ROOT%\src\core\yr_log.cpp" "%ROOT%\src\core\yr_published.cpp" "%ROOT%\src\core\yr_string.cpp" "%ROOT%\src\core\yr_hash_map.cpp" "%ROOT%\src\math\yr_random.cpp" || exit /b 1
"%OUT%\test_hair_style.exe" || exit /b 1
rem The same file without YR_HAIR (module option off): the asset is refused with NOT_BUILT.
if not exist "%OUT%\off\" mkdir "%OUT%\off"
"%CC%" %FLAGS% /Fe:"%OUT%\test_hair_style_off.exe" /Fo:"%OUT%\off\\" /Fd:"%OUT%\off\\" "%~dp0test_hair_style.cpp" "%ROOT%\src\physvis\yr_hair_style_asset.cpp" "%ROOT%\src\core\yr_array.cpp" "%ROOT%\src\core\yr_log.cpp" "%ROOT%\src\core\yr_published.cpp" "%ROOT%\src\core\yr_string.cpp" "%ROOT%\src\core\yr_hash_map.cpp" || exit /b 1
"%OUT%\test_hair_style_off.exe"
exit /b %ERRORLEVEL%
