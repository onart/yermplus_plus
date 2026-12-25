@echo off
setlocal
rem Script unit loading (spec-51 JR5) CPU unit test linked with the engine core. Calls MSVC directly, separate from the engine targets.
rem   build.bat           NDEBUG build, then run
rem   build.bat asan      same with /fsanitize=address
rem   build.bat debug     /MTd /D_DEBUG (debug iterators); NDEBUG stays so alerts do not break
rem ScriptRuntime compiles a source, registers its parts in a StageRegistry (SoftManager stores), places a JSON stage and runs the hooks.
rem Built with YR_SCRIPT_RELOAD=1 (hot reload is on in every mode here).
rem Engine dependency objs are built once into build\unit\scriptunit\MODE\deps; script sources and the test are rebuilt every time.

set "ROOT=%~dp0..\..\.."
for %%I in ("%ROOT%") do set "ROOT=%%~fI"
set "MODE=%~1"
if "%MODE%"=="" set "MODE=release"
set "OUT=%ROOT%\build\unit\scriptunit\%MODE%"
set "SCRIPT_SRC=%ROOT%\src\script"

if defined VCToolsInstallDir goto :have_vc
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`call "%VSWHERE%" -latest -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul 2>nul || exit /b 1
:have_vc

set "FLAGS=/nologo /std:c++17 /utf-8 /W4 /permissive- /EHs-c- /D_HAS_EXCEPTIONS=0 /DNDEBUG /DYR_PLATFORM_WINDOWS /DYR_INTERNAL /D_CRT_SECURE_NO_WARNINGS /DYR_SCRIPT_RELOAD=1 /I%ROOT%\externals"
set "CFLAGS=/nologo /W0 /DNDEBUG /DZSTD_DISABLE_ASM /DZSTD_LEGACY_SUPPORT=0 /I%ROOT%\externals"
if "%MODE%"=="release" (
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

if not exist "%OUT%\deps\done-2.txt" (
    if not exist "%OUT%\deps\" mkdir "%OUT%\deps"
    cl %CFLAGS% /MP /c /Fo:"%OUT%\deps\\" /Fd:"%OUT%\deps\\" "%ROOT%\externals\zstd\common\*.c" "%ROOT%\externals\zstd\decompress\*.c" "%ROOT%\externals\lz4\lz4.c" "%ROOT%\externals\monocypher\monocypher.c" "%ROOT%\externals\monocypher\monocypher-ed25519.c" || exit /b 1
    cl %FLAGS% /MP /c /Fo:"%OUT%\deps\\" /Fd:"%OUT%\deps\\" "%ROOT%\src\core\yr_generic_update.cpp" "%ROOT%\src\core\yr_update.cpp" "%ROOT%\src\core\yr_frame_stats.cpp" "%ROOT%\src\core\yr_soft_manager.cpp" "%ROOT%\src\core\yr_asset_manager.cpp" "%ROOT%\src\core\yr_device_lost.cpp" "%ROOT%\src\core\yr_thread_pool.cpp" "%ROOT%\src\core\yr_shared_ptr.cpp" "%ROOT%\src\core\yr_system.cpp" "%ROOT%\src\platform\yr_file.cpp" "%ROOT%\src\platform\yr_file_std.cpp" "%ROOT%\src\core\yr_log.cpp" "%ROOT%\src\core\yr_published.cpp" "%ROOT%\src\core\yr_map.cpp" "%ROOT%\src\core\yr_hash_map.cpp" "%ROOT%\src\core\yr_deque.cpp" "%ROOT%\src\core\yr_time.cpp" "%ROOT%\src\core\yr_mutex.cpp" "%ROOT%\src\core\yr_json.cpp" "%ROOT%\src\core\yr_array.cpp" "%ROOT%\src\core\yr_string.cpp" "%ROOT%\src\core\yr_stage_record.cpp" "%ROOT%\src\core\yr_stage.cpp" "%ROOT%\src\core\yr_transform.cpp" "%ROOT%\src\math\yr_math.cpp" || exit /b 1
    echo done> "%OUT%\deps\done-2.txt"
)

if not exist "%OUT%\test\" mkdir "%OUT%\test"
cl %FLAGS% /MP /Fe:"%OUT%\test\test_script_unit.exe" /Fo:"%OUT%\test\\" /Fd:"%OUT%\test\\" /I"%ROOT%\src" /I"%ROOT%\src\core" /I"%SCRIPT_SRC%" "%~dp0test_script_unit.cpp" "%SCRIPT_SRC%\yr_script_runtime.cpp" "%SCRIPT_SRC%\yr_script_pack_units.cpp" "%ROOT%\src\platform\yr_storage.cpp" "%ROOT%\src\core\yr_text_convert.cpp" "%SCRIPT_SRC%\yr_script_bundle.cpp" "%SCRIPT_SRC%\yr_script_policy.cpp" "%SCRIPT_SRC%\yr_script_compiler.cpp" "%SCRIPT_SRC%\yr_script_front.cpp" "%SCRIPT_SRC%\yr_script_check.cpp" "%SCRIPT_SRC%\yr_script_vm.cpp" "%SCRIPT_SRC%\yr_script_vm_run.cpp" "%SCRIPT_SRC%\yr_script_api.cpp" "%SCRIPT_SRC%\yr_script_api_core.cpp" "%OUT%\deps\*.obj" shell32.lib ole32.lib || exit /b 1
"%OUT%\test\test_script_unit.exe"
exit /b %ERRORLEVEL%
