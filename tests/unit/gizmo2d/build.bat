@echo off
setlocal
rem Tool 2D gizmo math and tool 2D camera (tool/ouroboros/yr_tool_gizmo2d.cpp, yr_tool_camera.cpp, spec-53 J2D-5) unit test. No GPU, window or stage.
rem   build.bat           MSVC /O2, then run
rem   build.bat asan      MSVC /fsanitize=address, then run
rem   build.bat mut       like release without running; used by a mutation runner with GIZMO2D_SRC and MUT_OUT set
rem Set GIZMO2D_SRC to take yr_tool_gizmo2d.cpp / yr_tool_camera.cpp from another directory (mutation copies).

set "ROOT=%~dp0..\..\.."
for %%I in ("%ROOT%") do set "ROOT=%%~fI"
set "MODE=%~1"
if "%MODE%"=="" set "MODE=release"
set "OUT=%ROOT%\build\unit\gizmo2d\%MODE%"
if "%GIZMO2D_SRC%"=="" set "GIZMO2D_SRC=%ROOT%\tool\ouroboros"
if not "%MUT_OUT%"=="" set "OUT=%MUT_OUT%"
if not exist "%OUT%\" mkdir "%OUT%"

if defined VCToolsInstallDir goto :have_vc
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`call "%VSWHERE%" -latest -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul 2>nul || exit /b 1
:have_vc

rem The tool sources include "../../src/..." relative to tool\ouroboros, so a mutation copy also finds them through the second /I.
set "BASE=/nologo /std:c++17 /utf-8 /permissive- /EHs-c- /D_HAS_EXCEPTIONS=0 /D_CRT_SECURE_NO_WARNINGS /DYR_PLATFORM_WINDOWS"
if "%MODE%"=="release" set "BASE=%BASE% /O2 /MT"
if "%MODE%"=="mut" set "BASE=%BASE% /O2 /MT"
if "%MODE%"=="asan" set "BASE=%BASE% /O1 /MT /Zi /fsanitize=address"
set "FLAGS=%BASE% /W4 /WX /wd4324 /I"%GIZMO2D_SRC%" /I"%ROOT%\tool\ouroboros""
rem Engine math/transform objects build once per mode (deps); the gizmo, the camera and the test build every time.
if not exist "%OUT%\deps\" mkdir "%OUT%\deps"
if not exist "%OUT%\deps\yr_transform.obj" (
    cl %BASE% /W3 /MP /c /Fo:"%OUT%\deps\\" /Fd:"%OUT%\deps\\" "%ROOT%\src\core\yr_transform.cpp" "%ROOT%\src\math\yr_math.cpp" "%ROOT%\src\math\yr_volume.cpp" "%ROOT%\src\core\yr_array.cpp" "%ROOT%\src\core\yr_log.cpp" "%ROOT%\src\core\yr_published.cpp" "%ROOT%\src\core\yr_string.cpp" || exit /b 1
)
cl %FLAGS% /Fe:"%OUT%\test_gizmo2d.exe" /Fo:"%OUT%\\" /Fd:"%OUT%\\" "%~dp0test_gizmo2d.cpp" "%GIZMO2D_SRC%\yr_tool_gizmo2d.cpp" "%GIZMO2D_SRC%\yr_tool_camera.cpp" "%OUT%\deps\*.obj" || exit /b 1
if "%MODE%"=="mut" exit /b 0
"%OUT%\test_gizmo2d.exe"
exit /b %ERRORLEVEL%
