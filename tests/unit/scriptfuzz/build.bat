@echo off
setlocal
rem Fuzzing (spec-51 JR6c). Calls MSVC directly, separate from the engine targets.
rem   build.bat           NDEBUG build, then run
rem   build.bat asan      same with /fsanitize=address
rem FRONT_SRC (default src\script) is where the interpreter sources come from (a mutation runner may point it at a mutated copy).
rem Own generator with a fixed seed: mutated sources, generated sources, bundle bytes and device cache bytes, until the time limit
rem (YR_FUZZ_SECONDS, default 60). Corpus: tests\unit\scriptdiff\units\diff. Real generated tables plus the no-op hand module probe.
rem No GPU: the graphics front functions come from tests\unit\stage\fake_gfx.cpp. Engine objs are built once into deps.

set "ROOT=%~dp0..\..\.."
for %%I in ("%ROOT%") do set "ROOT=%%~fI"
set "MODE=%~1"
if "%MODE%"=="" set "MODE=release"
set "OUT=%ROOT%\build\unit\scriptfuzz\%MODE%"
if "%FRONT_SRC%"=="" set "FRONT_SRC=%ROOT%\src\script"
set "SCRIPT_SRC=%ROOT%\src\script"

if defined VCToolsInstallDir goto :have_vc
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`call "%VSWHERE%" -latest -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul 2>nul || exit /b 1
:have_vc

rem The scene headers need a backend macro (clip convention); D3D11 is arbitrary (same as unit/scriptapi).
set "FLAGS=/nologo /std:c++17 /utf-8 /W4 /permissive- /EHs-c- /D_HAS_EXCEPTIONS=0 /DNDEBUG /DYR_PLATFORM_WINDOWS /DYR_INTERNAL /DYR_LIGHT2D /DYR_USE_D3D11 /D_CRT_SECURE_NO_WARNINGS /wd4324 /I%ROOT%\externals"
set "CFLAGS=/nologo /W0 /DNDEBUG /DZSTD_DISABLE_ASM /DZSTD_LEGACY_SUPPORT=0 /I%ROOT%\externals"
if "%MODE%"=="release" (
    set "FLAGS=%FLAGS% /O2 /MT"
    set "CFLAGS=%CFLAGS% /O2 /MT"
)
if "%MODE%"=="asan" (
    set "FLAGS=%FLAGS% /O1 /MT /Zi /fsanitize=address"
    set "CFLAGS=%CFLAGS% /O1 /MT /Zi /fsanitize=address"
)

if not exist "%OUT%\deps\done.txt" (
    if not exist "%OUT%\deps\" mkdir "%OUT%\deps"
    cl %CFLAGS% /MP /c /Fo:"%OUT%\deps\\" /Fd:"%OUT%\deps\\" "%ROOT%\externals\zstd\common\*.c" "%ROOT%\externals\zstd\decompress\*.c" "%ROOT%\externals\lz4\lz4.c" "%ROOT%\externals\monocypher\monocypher.c" "%ROOT%\externals\monocypher\monocypher-ed25519.c" || exit /b 1
    cl %FLAGS% /MP /c /Fo:"%OUT%\deps\\" /Fd:"%OUT%\deps\\" "%ROOT%\src\core\yr_generic_update.cpp" "%ROOT%\src\core\yr_update.cpp" "%ROOT%\src\core\yr_frame_stats.cpp" "%ROOT%\src\core\yr_soft_manager.cpp" "%ROOT%\src\core\yr_asset_manager.cpp" "%ROOT%\src\core\yr_device_lost.cpp" "%ROOT%\src\core\yr_thread_pool.cpp" "%ROOT%\src\core\yr_shared_ptr.cpp" "%ROOT%\src\core\yr_system.cpp" "%ROOT%\src\platform\yr_file.cpp" "%ROOT%\src\platform\yr_file_std.cpp" "%ROOT%\src\core\yr_log.cpp" "%ROOT%\src\core\yr_published.cpp" "%ROOT%\src\core\yr_map.cpp" "%ROOT%\src\core\yr_hash_map.cpp" "%ROOT%\src\core\yr_deque.cpp" "%ROOT%\src\core\yr_time.cpp" "%ROOT%\src\core\yr_mutex.cpp" "%ROOT%\src\core\yr_json.cpp" "%ROOT%\src\core\yr_array.cpp" "%ROOT%\src\core\yr_string.cpp" "%ROOT%\src\core\yr_stage_record.cpp" "%ROOT%\src\core\yr_stage.cpp" "%ROOT%\src\scene\yr_stage_scene.cpp" "%ROOT%\src\scene\yr_scene.cpp" "%ROOT%\src\scene\yr_material.cpp" "%ROOT%\src\scene\yr_occlusion.cpp" "%ROOT%\src\scene\yr_cluster.cpp" "%ROOT%\src\core\yr_exec_graph.cpp" "%ROOT%\src\core\yr_transform.cpp" "%ROOT%\src\core\yr_ticket_vector.cpp" "%ROOT%\src\core\yr_mesh_asset.cpp" "%ROOT%\src\core\yr_vertex_layout.cpp" "%ROOT%\src\core\yr_model_asset.cpp" "%ROOT%\src\math\yr_volume.cpp" "%ROOT%\src\math\yr_projection.cpp" "%ROOT%\src\math\yr_math.cpp" "%ROOT%\src\math\yr_random.cpp" "%ROOT%\tests\unit\stage\fake_gfx.cpp" "%ROOT%\tests\unit\stage\fake_sprite.cpp" "%ROOT%\tests\unit\stage\fake_draw2d.cpp" "%ROOT%\src\scene\yr_stage_scene2d.cpp" "%ROOT%\src\scene\yr_sprite_sheet.cpp" "%ROOT%\src\scene\yr_sprite_anim.cpp" "%ROOT%\src\scene\yr_sprite_anim_renderer.cpp" "%ROOT%\src\scene\yr_tile_map_data.cpp" "%ROOT%\src\scene\yr_camera_rig2d.cpp" "%ROOT%\src\scene\yr_gradient2d.cpp" "%ROOT%\src\scene\yr_mask2d.cpp" "%ROOT%\src\font\yr_text_layout.cpp" "%ROOT%\src\scene\yr_material2d_asset.cpp" || exit /b 1
    echo done> "%OUT%\deps\done.txt"
)


if not exist "%OUT%\test\" mkdir "%OUT%\test"
cl %FLAGS% /MP /Fe:"%OUT%\test\test_script_fuzz.exe" /Fo:"%OUT%\test\\" /Fd:"%OUT%\test\\" /DYR_SCRIPT_RELOAD=1 /I"%ROOT%\src" /I"%ROOT%\src\core" /I"%FRONT_SRC%" "%~dp0test_script_fuzz.cpp" "%FRONT_SRC%\yr_script_runtime.cpp" "%FRONT_SRC%\yr_script_bundle.cpp" "%FRONT_SRC%\yr_script_compiler.cpp" "%FRONT_SRC%\yr_script_front.cpp" "%FRONT_SRC%\yr_script_check.cpp" "%FRONT_SRC%\yr_script_vm.cpp" "%FRONT_SRC%\yr_script_vm_run.cpp" "%FRONT_SRC%\yr_script_api.cpp" "%FRONT_SRC%\yr_script_api_core.cpp" "%SCRIPT_SRC%\gen\yr_script_api_time.cpp" "%SCRIPT_SRC%\gen\yr_script_api_math.cpp" "%SCRIPT_SRC%\gen\yr_script_api_log.cpp" "%SCRIPT_SRC%\gen\yr_script_api_scene.cpp" "%OUT%\deps\*.obj" || exit /b 1
if defined YR_NO_RUN exit /b 0
rem Engine log lines go to stdout by the thousands (diagnostics, limit-break call traces); the test writes its own lines to stderr.
"%OUT%\test\test_script_fuzz.exe" "%ROOT%\tests\unit\scriptdiff\units\diff" >nul
exit /b %ERRORLEVEL%
