@echo off
setlocal
rem 3D physics intake (spec-59 PJ1) CPU unit test, no GPU: coordinate signs, filter bits, determinism hash, pyramid step timing.
rem Calls MSVC directly, separate from the engine targets. Jolt (externals/jolt/Jolt) is compiled once per variant into deps_jolt.
rem The Jolt defines match cmake/YrExternals.cmake (ObjectLayer 32 bits, SSE4.2, no AVX/FMA, cross platform deterministic).
rem   build.bat           NDEBUG /O2 /MT, deterministic, then run
rem   build.bat nodet     like release but without JPH_CROSS_PLATFORM_DETERMINISTIC (cost measurement)
rem   build.bat asan      /fsanitize=address, then run
rem Set NORUN=1 to build without running.

set "ROOT=%~dp0..\..\.."
for %%I in ("%ROOT%") do set "ROOT=%%~fI"
set "MODE=%~1"
if "%MODE%"=="" set "MODE=release"
set "OUT=%ROOT%\build\unit\physics3d\%MODE%"
set "JOLT=%ROOT%\externals\jolt"

rem vcvars once: skip when the caller already ran it.
if defined VCToolsInstallDir goto :have_vc
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`call "%VSWHERE%" -latest -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul 2>nul || exit /b 1
:have_vc

set "JDEFS=/DJPH_OBJECT_LAYER_BITS=32 /DJPH_USE_SSE4_1 /DJPH_USE_SSE4_2"
if not "%MODE%"=="nodet" set "JDEFS=%JDEFS% /DJPH_CROSS_PLATFORM_DETERMINISTIC"
set "COMMON=/nologo /std:c++17 /utf-8 /permissive- /EHs-c- /D_HAS_EXCEPTIONS=0 /GR- /DNDEBUG /D_CRT_SECURE_NO_WARNINGS %JDEFS% /I%JOLT%"
set "FLAGS=%COMMON% /W4 /DYR_PLATFORM_WINDOWS /DYR_INTERNAL /wd4127"
set "JFLAGS=%COMMON% /W0"
if "%MODE%"=="asan" (
    set "FLAGS=%FLAGS% /O1 /MT /Zi /fsanitize=address"
    set "JFLAGS=%JFLAGS% /O1 /MT /Zi /fsanitize=address"
) else (
    set "FLAGS=%FLAGS% /O2 /MT"
    set "JFLAGS=%JFLAGS% /O2 /MT"
)

if not exist "%OUT%\deps_jolt\done.txt" (
    if not exist "%OUT%\deps_jolt\" mkdir "%OUT%\deps_jolt"
    rem Every Jolt source but the GPU compute back ends (DX12, VK, MTL, CPU), which the engine build turns off too.
    (for /r "%JOLT%\Jolt" %%F in (*.cpp) do (
        echo %%F | findstr /i /c:"\Compute\DX12\" /c:"\Compute\VK\" /c:"\Compute\MTL\" /c:"\Compute\CPU\" >nul || echo "%%F"
    )) > "%OUT%\deps_jolt\sources.rsp"
    rem Objects are named after their source; Jolt has no two sources with one name.
    cl %JFLAGS% /MP /c /Fo:"%OUT%\deps_jolt\\" /Fd:"%OUT%\deps_jolt\\" @"%OUT%\deps_jolt\sources.rsp" || exit /b 1
    echo done> "%OUT%\deps_jolt\done.txt"
)

if not exist "%OUT%\test\" mkdir "%OUT%\test"
cl %FLAGS% /MP /Fe:"%OUT%\test\test_physics3d.exe" /Fo:"%OUT%\test\\" /Fd:"%OUT%\test\\" "%~dp0test_physics3d.cpp" "%ROOT%\src\core\yr_time.cpp" "%ROOT%\src\core\yr_system.cpp" "%OUT%\deps_jolt\*.obj" || exit /b 1
if defined NORUN exit /b 0
"%OUT%\test\test_physics3d.exe"
exit /b %ERRORLEVEL%
