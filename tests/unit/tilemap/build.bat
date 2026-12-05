@echo off
setlocal
rem Tile map data and TILE_SET / TILE_MAP reading (spec-31 OS2a-b, src/scene/yr_tile_map_data.cpp) CPU unit test, no GPU. Calls MSVC directly, separate from the engine targets.
rem   build.bat           MSVC /O2 /MT, then run
rem   build.bat asan      MSVC /fsanitize=address, then run
rem   build.bat clang     clang-cl from the VS install, then run

set "ROOT=%~dp0..\..\.."
for %%I in ("%ROOT%") do set "ROOT=%%~fI"
set "MODE=%~1"
if "%MODE%"=="" set "MODE=release"
set "OUT=%ROOT%\build\unit\tilemap\%MODE%"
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
"%CC%" %FLAGS% /Fe:"%OUT%\test_tilemap.exe" /Fo:"%OUT%\\" /Fd:"%OUT%\\" "%~dp0test_tilemap.cpp" "%ROOT%\src\scene\yr_tile_map_data.cpp" "%ROOT%\src\core\yr_json.cpp" "%ROOT%\src\math\yr_volume.cpp" "%ROOT%\src\math\yr_math.cpp" "%ROOT%\src\core\yr_array.cpp" "%ROOT%\src\core\yr_log.cpp" "%ROOT%\src\core\yr_published.cpp" "%ROOT%\src\core\yr_string.cpp" "%ROOT%\src\core\yr_hash_map.cpp" || exit /b 1
"%OUT%\test_tilemap.exe"
exit /b %ERRORLEVEL%
