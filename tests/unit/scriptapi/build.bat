@echo off
setlocal
rem Script engine API (spec-51 JR4) CPU unit test linked with the engine. Calls MSVC directly, separate from the engine targets.
rem   build.bat           NDEBUG build, then run
rem   build.bat asan      same with /fsanitize=address
rem   build.bat debug     /MTd /D_DEBUG (debug iterators); NDEBUG stays so alerts do not break
rem Compiles the real generated tables (src\script\gen, all but asset: its thunks call the graphics fronts) and the built-in stage parts (src\scene\yr_stage_scene.cpp), runs the sample
rem parts tests\tool\sample_game\...\orbit.yrs and tests\gpu\scripts\gputest\turn.yrs through ScriptCompiler + ScriptVm.
rem No GPU: the graphics front functions come from tests\unit\stage\fake_gfx.cpp.
rem Engine dependency objs are built once into build\unit\scriptapi\MODE\deps; script sources and the test are rebuilt every time.

set "ROOT=%~dp0..\..\.."
for %%I in ("%ROOT%") do set "ROOT=%%~fI"
set "MODE=%~1"
if "%MODE%"=="" set "MODE=release"
set "OUT=%ROOT%\build\unit\scriptapi\%MODE%"
set "SCRIPT_SRC=%ROOT%\src\script"

if defined VCToolsInstallDir goto :have_vc
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`call "%VSWHERE%" -latest -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul 2>nul || exit /b 1
:have_vc

rem The scene headers need a backend macro (clip convention); D3D11 is arbitrary (same as unit/stage).
set "FLAGS=/nologo /std:c++17 /utf-8 /W4 /permissive- /EHs-c- /D_HAS_EXCEPTIONS=0 /DNDEBUG /DYR_PLATFORM_WINDOWS /DYR_INTERNAL /DYR_LIGHT2D /DYR_USE_D3D11 /D_CRT_SECURE_NO_WARNINGS /I%ROOT%\externals"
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

if not exist "%OUT%\deps\done.txt" (
    if not exist "%OUT%\deps\" mkdir "%OUT%\deps"
    cl %CFLAGS% /MP /c /Fo:"%OUT%\deps\\" /Fd:"%OUT%\deps\\" "%ROOT%\externals\zstd\common\*.c" "%ROOT%\externals\zstd\decompress\*.c" "%ROOT%\externals\lz4\lz4.c" || exit /b 1
    cl %FLAGS% /MP /c /Fo:"%OUT%\deps\\" /Fd:"%OUT%\deps\\" "%ROOT%\src\core\yr_generic_update.cpp" "%ROOT%\src\core\yr_update.cpp" "%ROOT%\src\core\yr_frame_stats.cpp" "%ROOT%\src\core\yr_asset_manager.cpp" "%ROOT%\src\core\yr_device_lost.cpp" "%ROOT%\src\core\yr_thread_pool.cpp" "%ROOT%\src\core\yr_shared_ptr.cpp" "%ROOT%\src\core\yr_system.cpp" "%ROOT%\src\platform\yr_file.cpp" "%ROOT%\src\platform\yr_file_std.cpp" "%ROOT%\src\core\yr_log.cpp" "%ROOT%\src\core\yr_published.cpp" "%ROOT%\src\core\yr_map.cpp" "%ROOT%\src\core\yr_hash_map.cpp" "%ROOT%\src\core\yr_deque.cpp" "%ROOT%\src\core\yr_time.cpp" "%ROOT%\src\core\yr_mutex.cpp" "%ROOT%\src\core\yr_json.cpp" "%ROOT%\src\core\yr_array.cpp" "%ROOT%\src\core\yr_string.cpp" "%ROOT%\src\core\yr_stage_record.cpp" "%ROOT%\src\core\yr_stage.cpp" "%ROOT%\src\scene\yr_stage_scene.cpp" "%ROOT%\src\scene\yr_scene.cpp" "%ROOT%\src\scene\yr_material.cpp" "%ROOT%\src\scene\yr_occlusion.cpp" "%ROOT%\src\scene\yr_cluster.cpp" "%ROOT%\src\core\yr_exec_graph.cpp" "%ROOT%\src\core\yr_transform.cpp" "%ROOT%\src\core\yr_ticket_vector.cpp" "%ROOT%\src\core\yr_mesh_asset.cpp" "%ROOT%\src\core\yr_vertex_layout.cpp" "%ROOT%\src\core\yr_model_asset.cpp" "%ROOT%\src\math\yr_volume.cpp" "%ROOT%\src\math\yr_projection.cpp" "%ROOT%\src\math\yr_math.cpp" "%ROOT%\tests\unit\stage\fake_gfx.cpp" "%ROOT%\tests\unit\stage\fake_sprite.cpp" "%ROOT%\tests\unit\stage\fake_draw2d.cpp" "%ROOT%\src\scene\yr_stage_scene2d.cpp" "%ROOT%\src\scene\yr_sprite_sheet.cpp" "%ROOT%\src\scene\yr_sprite_anim.cpp" "%ROOT%\src\scene\yr_sprite_anim_renderer.cpp" "%ROOT%\src\scene\yr_tile_map_data.cpp" "%ROOT%\src\scene\yr_camera_rig2d.cpp" "%ROOT%\src\scene\yr_gradient2d.cpp" "%ROOT%\src\scene\yr_mask2d.cpp" "%ROOT%\src\font\yr_text_layout.cpp" "%ROOT%\src\scene\yr_material2d_asset.cpp" || exit /b 1
    echo done> "%OUT%\deps\done.txt"
)

if not exist "%OUT%\test\" mkdir "%OUT%\test"
cl %FLAGS% /MP /Fe:"%OUT%\test\test_script_api.exe" /Fo:"%OUT%\test\\" /Fd:"%OUT%\test\\" /I"%ROOT%\src" /I"%ROOT%\src\core" /I"%SCRIPT_SRC%" "%~dp0test_script_api.cpp" "%SCRIPT_SRC%\yr_script_compiler.cpp" "%SCRIPT_SRC%\yr_script_front.cpp" "%SCRIPT_SRC%\yr_script_check.cpp" "%SCRIPT_SRC%\yr_script_vm.cpp" "%SCRIPT_SRC%\yr_script_vm_run.cpp" "%SCRIPT_SRC%\yr_script_api.cpp" "%SCRIPT_SRC%\yr_script_api_core.cpp" "%SCRIPT_SRC%\gen\yr_script_api_time.cpp" "%SCRIPT_SRC%\gen\yr_script_api_math.cpp" "%SCRIPT_SRC%\gen\yr_script_api_log.cpp" "%SCRIPT_SRC%\gen\yr_script_api_scene.cpp" "%OUT%\deps\*.obj" || exit /b 1
"%OUT%\test\test_script_api.exe" "%ROOT%\tests\tool\sample_game\code\game\parts\orbit.yrs" "%ROOT%\tests\gpu\scripts\gputest\turn.yrs"
exit /b %ERRORLEVEL%
