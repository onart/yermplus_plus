@echo off
setlocal
rem SoftManager (spec-51 JR1) CPU unit test. Calls MSVC directly, separate from the engine targets.
rem   build.bat           NDEBUG build, then run
rem   build.bat asan      same with /fsanitize=address
rem   build.bat mut       like release; used by the mutation runner with SOFT_SRC set
rem   build.bat debug     /MTd /D_DEBUG (debug iterators); NDEBUG stays so alerts do not break
rem Engine dependency objs (ECS, scheduler, log) are built once into build\unit\softmanager\MODE\deps
rem and reused. yr_soft_manager.cpp and the test are rebuilt every time.
rem Set SOFT_SRC to compile yr_soft_manager.cpp from another directory (mutation copies).

set "ROOT=%~dp0..\..\.."
for %%I in ("%ROOT%") do set "ROOT=%%~fI"
set "MODE=%~1"
if "%MODE%"=="" set "MODE=release"
set "OUT=%ROOT%\build\unit\softmanager\%MODE%"
if "%SOFT_SRC%"=="" set "SOFT_SRC=%ROOT%\src\core"

rem vcvars once: skip when the caller already ran it (mutation runner).
if defined VCToolsInstallDir goto :have_vc
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`call "%VSWHERE%" -latest -property installationPath`) do set "VS=%%i"
rem vcvars itself looks for vswhere on PATH and prints a harmless error when it is not there.
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul 2>nul || exit /b 1
:have_vc

set "FLAGS=/nologo /std:c++17 /utf-8 /W4 /permissive- /EHs-c- /D_HAS_EXCEPTIONS=0 /DNDEBUG /DYR_PLATFORM_WINDOWS /DYR_INTERNAL /D_CRT_SECURE_NO_WARNINGS /I%ROOT%\externals"
if "%MODE%"=="mut" set "MODE_FLAGS=release"
if "%MODE%"=="release" set "MODE_FLAGS=release"
if "%MODE_FLAGS%"=="release" set "FLAGS=%FLAGS% /O2 /MT"
if "%MODE%"=="asan" set "FLAGS=%FLAGS% /O1 /MT /Zi /fsanitize=address"
if "%MODE%"=="debug" set "FLAGS=%FLAGS% /Od /MTd /D_DEBUG /D_ITERATOR_DEBUG_LEVEL=2"

if not exist "%OUT%\deps\done.txt" (
    if not exist "%OUT%\deps\" mkdir "%OUT%\deps"
    cl %FLAGS% /MP /c /Fo:"%OUT%\deps\\" /Fd:"%OUT%\deps\\" "%ROOT%\src\core\yr_generic_update.cpp" "%ROOT%\src\core\yr_update.cpp" "%ROOT%\src\core\yr_frame_stats.cpp" "%ROOT%\src\core\yr_log.cpp" "%ROOT%\src\core\yr_time.cpp" "%ROOT%\src\core\yr_mutex.cpp" "%ROOT%\src\core\yr_published.cpp" "%ROOT%\src\core\yr_system.cpp" "%ROOT%\src\core\yr_shared_ptr.cpp" "%ROOT%\src\core\yr_map.cpp" "%ROOT%\src\core\yr_hash_map.cpp" "%ROOT%\src\core\yr_deque.cpp" "%ROOT%\src\core\yr_string.cpp" "%ROOT%\src\core\yr_array.cpp" || exit /b 1
    echo done> "%OUT%\deps\done.txt"
)

if not exist "%OUT%\test\" mkdir "%OUT%\test"
cl %FLAGS% /MP /Fe:"%OUT%\test\test_soft_manager.exe" /Fo:"%OUT%\test\\" /Fd:"%OUT%\test\\" /I"%ROOT%\src\core" "%~dp0test_soft_manager.cpp" "%SOFT_SRC%\yr_soft_manager.cpp" "%OUT%\deps\*.obj" || exit /b 1
"%OUT%\test\test_soft_manager.exe"
exit /b %ERRORLEVEL%
