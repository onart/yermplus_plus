@echo off
setlocal
rem Game export (tool/ouroboros/yr_tool_export.h, spec-17 T8) unit test. Windows only (the tool is Windows only).
rem   build.bat           MSVC /O2, then run
rem   build.bat asan      MSVC /fsanitize=address, then run
rem   build.bat mut       like release without running; used by a mutation runner with EXPORT_SRC and MUT_OUT set
rem Set EXPORT_SRC to take yr_tool_export.h/.cpp and yr_tool_project.h/.cpp from another directory (mutation copies).

set "ROOT=%~dp0..\..\.."
for %%I in ("%ROOT%") do set "ROOT=%%~fI"
set "MODE=%~1"
if "%MODE%"=="" set "MODE=release"
set "OUT=%ROOT%\build\unit\export\%MODE%"
if "%EXPORT_SRC%"=="" set "EXPORT_SRC=%ROOT%\tool\ouroboros"
if not "%MUT_OUT%"=="" set "OUT=%MUT_OUT%"
if not exist "%OUT%\" mkdir "%OUT%"

if defined VCToolsInstallDir goto :have_vc
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`call "%VSWHERE%" -latest -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul 2>nul || exit /b 1
:have_vc

rem The export code includes "../../src/core/..." relative to tool\ouroboros, so a mutation copy also finds them through the second /I.
set "BASE=/nologo /std:c++17 /utf-8 /permissive- /EHs-c- /D_HAS_EXCEPTIONS=0 /D_CRT_SECURE_NO_WARNINGS"
if "%MODE%"=="release" set "BASE=%BASE% /O2 /MT"
if "%MODE%"=="mut" set "BASE=%BASE% /O2 /MT"
if "%MODE%"=="asan" set "BASE=%BASE% /O1 /MT /Zi /fsanitize=address"
set "FLAGS=%BASE% /W4 /WX /I"%EXPORT_SRC%" /I"%ROOT%\tool\ouroboros""
rem Engine string/json objects and the game build (GameBuild, linked by ExportChain) build once per mode (deps); the export code and the test every time.
if not exist "%OUT%\deps\" mkdir "%OUT%\deps"
if not exist "%OUT%\deps\monocypher-ed25519.obj" (
    cl /nologo /W0 /O2 /MT /c /Fo:"%OUT%\deps\\" "%ROOT%\externals\monocypher\monocypher.c" "%ROOT%\externals\monocypher\monocypher-ed25519.c" || exit /b 1
    cl %BASE% /W3 /MP /I"%ROOT%\externals" /c /Fo:"%OUT%\deps\\" /Fd:"%OUT%\deps\\" "%ROOT%\src\core\yr_json.cpp" "%ROOT%\src\core\yr_string.cpp" "%ROOT%\src\core\yr_array.cpp" "%ROOT%\src\core\yr_log.cpp" "%ROOT%\src\core\yr_published.cpp" "%ROOT%\src\core\yr_map.cpp" "%ROOT%\src\core\yr_mutex.cpp" "%ROOT%\src\script\yr_script_bundle.cpp" "%ROOT%\tool\ouroboros\yr_tool_game.cpp" || exit /b 1
)
cl %FLAGS% /Fe:"%OUT%\test_export.exe" /Fo:"%OUT%\\" /Fd:"%OUT%\\" "%~dp0test_export.cpp" "%EXPORT_SRC%\yr_tool_export.cpp" "%EXPORT_SRC%\yr_tool_project.cpp" "%ROOT%\src\script\yr_script_policy.cpp" "%ROOT%\src\script\yr_script_api.cpp" "%OUT%\deps\*.obj" || exit /b 1
if "%MODE%"=="mut" exit /b 0
"%OUT%\test_export.exe"
exit /b %ERRORLEVEL%
