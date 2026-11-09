@echo off
setlocal
rem Stage (spec-12 J1) CPU unit test. Calls MSVC directly, separate from the engine targets.
rem   build.bat           NDEBUG build, twice (YR_STAGE_REF_CHECK=1 and 0), then run both
rem   build.bat asan      same with /fsanitize=address
rem   build.bat mut       like release; used by the mutation runner with STAGE_SRC set
rem   build.bat debug     /MTd /D_DEBUG (debug iterators); NDEBUG stays so alerts do not break
rem Engine dependency objs (ECS, asset manager, pack reader, zstd, lz4) are built once into
rem build\unit\stage\MODE\deps and reused. Stage sources and the test are rebuilt every time.
rem Set STAGE_SRC to compile the stage sources from another directory (mutation copies).

set "ROOT=%~dp0..\..\.."
for %%I in ("%ROOT%") do set "ROOT=%%~fI"
set "MODE=%~1"
if "%MODE%"=="" set "MODE=release"
set "OUT=%ROOT%\build\unit\stage\%MODE%"
if "%STAGE_SRC%"=="" set "STAGE_SRC=%ROOT%\src\core"

rem vcvars once: skip when the caller already ran it (mutation runner).
if defined VCToolsInstallDir goto :have_vc
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`call "%VSWHERE%" -latest -property installationPath`) do set "VS=%%i"
rem vcvars itself looks for vswhere on PATH and prints a harmless error when it is not there.
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul 2>nul || exit /b 1
:have_vc

set "FLAGS=/nologo /std:c++17 /utf-8 /W4 /permissive- /EHs-c- /D_HAS_EXCEPTIONS=0 /DNDEBUG /DYR_PLATFORM_WINDOWS /DYR_INTERNAL /D_CRT_SECURE_NO_WARNINGS /I%ROOT%\externals"
set "CFLAGS=/nologo /W0 /DNDEBUG /DZSTD_DISABLE_ASM /DZSTD_LEGACY_SUPPORT=0 /I%ROOT%\externals"
if "%MODE%"=="mut" set "MODE_FLAGS=release"
if "%MODE%"=="release" set "MODE_FLAGS=release"
if "%MODE_FLAGS%"=="release" (
    set "FLAGS=%FLAGS% /O2 /MT"
    set "CFLAGS=%CFLAGS% /O2 /MT"
)
if "%MODE%"=="asan" (
    set "FLAGS=%FLAGS% /O1 /MT /Zi /fsanitize=address"
    set "CFLAGS=%CFLAGS% /O1 /MT /Zi /fsanitize=address"
)
if "%MODE%"=="debug" (
    set "FLAGS=%FLAGS% /Od /MTd /D_DEBUG /D_ITERATOR_DEBUG_LEVEL=2"
    set "CFLAGS=%CFLAGS% /Od /MTd /D_DEBUG"
)

if not exist "%OUT%\deps\done.txt" (
    if not exist "%OUT%\deps\" mkdir "%OUT%\deps"
    cl %CFLAGS% /MP /c /Fo:"%OUT%\deps\\" /Fd:"%OUT%\deps\\" "%ROOT%\externals\zstd\common\*.c" "%ROOT%\externals\zstd\decompress\*.c" "%ROOT%\externals\lz4\lz4.c" || exit /b 1
    cl %FLAGS% /MP /c /Fo:"%OUT%\deps\\" /Fd:"%OUT%\deps\\" "%ROOT%\src\core\yr_generic_update.cpp" "%ROOT%\src\core\yr_update.cpp" "%ROOT%\src\core\yr_asset_manager.cpp" "%ROOT%\src\core\yr_thread_pool.cpp" "%ROOT%\src\core\yr_shared_ptr.cpp" "%ROOT%\src\core\yr_system.cpp" "%ROOT%\src\platform\yr_file.cpp" "%ROOT%\src\platform\yr_file_std.cpp" || exit /b 1
    echo done> "%OUT%\deps\done.txt"
)

set "FAILED=0"
for %%C in (1 0) do (
    if not exist "%OUT%\check%%C\" mkdir "%OUT%\check%%C"
    cl %FLAGS% /MP /DYR_STAGE_REF_CHECK=%%C /Fe:"%OUT%\check%%C\test_stage.exe" /Fo:"%OUT%\check%%C\\" /Fd:"%OUT%\check%%C\\" /I"%STAGE_SRC%" /I"%ROOT%\src\core" "%~dp0test_stage.cpp" "%STAGE_SRC%\yr_stage_record.cpp" "%STAGE_SRC%\yr_stage.cpp" "%OUT%\deps\*.obj" || exit /b 1
    "%OUT%\check%%C\test_stage.exe" || set "FAILED=1"
)
exit /b %FAILED%
