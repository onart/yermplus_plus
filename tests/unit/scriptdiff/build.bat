@echo off
setlocal
rem Bake vs interpret differential test (spec-51 JR6a). Calls MSVC directly, separate from the engine targets.
rem   build.bat           NDEBUG build, then run
rem   build.bat asan      same with /fsanitize=address
rem FRONT_SRC (default src\script) is where the interpreter sources come from (a mutation runner may point it at a mutated copy).
rem The same sources units\diff\*.yrs go two ways: the generator (tools\yr_scripting, built here with its stubs from the real clang-cl) bakes
rem the hard unit diff into C++ linked into the test, and the test loads them as an interpreted unit through ScriptRuntime with the real
rem generated tables (src\script\gen: core, time, math, log, scene) plus the hand table of the record module probe (probe.h). The test
rem places one stage each way, runs frames and compares the stage text, the probe records and the destroy order byte for byte.
rem No GPU: the graphics front functions come from tests\unit\stage\fake_gfx.cpp. Engine objs are built once into deps.

set "ROOT=%~dp0..\..\.."
for %%I in ("%ROOT%") do set "ROOT=%%~fI"
set "MODE=%~1"
if "%MODE%"=="" set "MODE=release"
set "OUT=%ROOT%\build\unit\scriptdiff\%MODE%"
if "%FRONT_SRC%"=="" set "FRONT_SRC=%ROOT%\src\script"
set "SCRIPT_SRC=%ROOT%\src\script"
set "SCRIPTING_SRC=%ROOT%\tools\yr_scripting"

if defined VCToolsInstallDir goto :have_vc
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`call "%VSWHERE%" -latest -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul 2>nul || exit /b 1
:have_vc

rem The scene headers need a backend macro (clip convention); D3D11 is arbitrary (same as unit/scriptapi).
set "FLAGS=/nologo /std:c++17 /utf-8 /W4 /permissive- /EHs-c- /D_HAS_EXCEPTIONS=0 /DNDEBUG /DYR_PLATFORM_WINDOWS /DYR_INTERNAL /DYR_USE_D3D11 /D_CRT_SECURE_NO_WARNINGS /wd4324 /I%ROOT%\externals"
set "CFLAGS=/nologo /W0 /DNDEBUG /DZSTD_DISABLE_ASM /DZSTD_LEGACY_SUPPORT=0 /I%ROOT%\externals"
set "TFLAGS=/nologo /std:c++17 /utf-8 /W4 /permissive- /EHs-c- /D_HAS_EXCEPTIONS=0 /DNDEBUG /D_CRT_SECURE_NO_WARNINGS /wd4324 /O2 /MT /I%ROOT%\externals"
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
    cl %FLAGS% /MP /c /Fo:"%OUT%\deps\\" /Fd:"%OUT%\deps\\" "%ROOT%\src\core\yr_generic_update.cpp" "%ROOT%\src\core\yr_update.cpp" "%ROOT%\src\core\yr_frame_stats.cpp" "%ROOT%\src\core\yr_soft_manager.cpp" "%ROOT%\src\core\yr_asset_manager.cpp" "%ROOT%\src\core\yr_thread_pool.cpp" "%ROOT%\src\core\yr_shared_ptr.cpp" "%ROOT%\src\core\yr_system.cpp" "%ROOT%\src\platform\yr_file.cpp" "%ROOT%\src\platform\yr_file_std.cpp" "%ROOT%\src\core\yr_log.cpp" "%ROOT%\src\core\yr_published.cpp" "%ROOT%\src\core\yr_map.cpp" "%ROOT%\src\core\yr_hash_map.cpp" "%ROOT%\src\core\yr_deque.cpp" "%ROOT%\src\core\yr_time.cpp" "%ROOT%\src\core\yr_mutex.cpp" "%ROOT%\src\core\yr_json.cpp" "%ROOT%\src\core\yr_array.cpp" "%ROOT%\src\core\yr_string.cpp" "%ROOT%\src\core\yr_stage_record.cpp" "%ROOT%\src\core\yr_stage.cpp" "%ROOT%\src\scene\yr_stage_scene.cpp" "%ROOT%\src\scene\yr_scene.cpp" "%ROOT%\src\scene\yr_material.cpp" "%ROOT%\src\scene\yr_occlusion.cpp" "%ROOT%\src\scene\yr_cluster.cpp" "%ROOT%\src\core\yr_exec_graph.cpp" "%ROOT%\src\core\yr_transform.cpp" "%ROOT%\src\core\yr_ticket_vector.cpp" "%ROOT%\src\core\yr_mesh_asset.cpp" "%ROOT%\src\core\yr_vertex_layout.cpp" "%ROOT%\src\core\yr_model_asset.cpp" "%ROOT%\src\math\yr_volume.cpp" "%ROOT%\src\math\yr_projection.cpp" "%ROOT%\src\math\yr_math.cpp" "%ROOT%\tests\unit\stage\fake_gfx.cpp" "%ROOT%\tests\unit\stage\fake_sprite.cpp" "%ROOT%\tests\unit\stage\fake_draw2d.cpp" "%ROOT%\src\scene\yr_stage_scene2d.cpp" "%ROOT%\src\scene\yr_sprite_sheet.cpp" "%ROOT%\src\scene\yr_sprite_anim.cpp" "%ROOT%\src\scene\yr_sprite_anim_renderer.cpp" "%ROOT%\src\scene\yr_tile_map_data.cpp" "%ROOT%\src\scene\yr_camera_rig2d.cpp" "%ROOT%\src\scene\yr_gradient2d.cpp" "%ROOT%\src\scene\yr_mask2d.cpp" "%ROOT%\src\font\yr_text_layout.cpp" "%ROOT%\src\scene\yr_material2d_asset.cpp" || exit /b 1
    echo done> "%OUT%\deps\done.txt"
)

rem 1) generator (always release, tools\yr_scripting) and stubs from the real clang-cl
set "CLANG=%YR_SCRIPTING_CLANG%"
if "%CLANG%"=="" set "CLANG=%VCINSTALLDIR%Tools\Llvm\x64\bin\clang-cl.exe"
if not exist "%CLANG%" (
    echo [scriptdiff] no clang-cl: %CLANG%
    exit /b 1
)
set "TOOLOUT=%OUT%\tool"
if not exist "%TOOLOUT%\deps\" mkdir "%TOOLOUT%\deps"
if not exist "%TOOLOUT%\deps\done.txt" (
    cl /nologo /W0 /O2 /MT /c /Fo:"%TOOLOUT%\deps\\" "%ROOT%\externals\monocypher\monocypher.c" "%ROOT%\externals\monocypher\monocypher-ed25519.c" || exit /b 1
    cl %TFLAGS% /MP /c /Fo:"%TOOLOUT%\deps\\" /Fd:"%TOOLOUT%\deps\\" "%ROOT%\src\core\yr_array.cpp" "%ROOT%\src\core\yr_json.cpp" "%ROOT%\src\core\yr_log.cpp" "%ROOT%\src\core\yr_map.cpp" "%ROOT%\src\core\yr_published.cpp" "%ROOT%\src\core\yr_string.cpp" || exit /b 1
    echo done> "%TOOLOUT%\deps\done.txt"
)
cl %TFLAGS% /MP /Fe:"%TOOLOUT%\yr_scripting.exe" /Fo:"%TOOLOUT%\\" /Fd:"%TOOLOUT%\\" /I"%SCRIPTING_SRC%" /I"%SCRIPT_SRC%" /I"%ROOT%\src\core" "%SCRIPTING_SRC%\yr_scripting.cpp" "%SCRIPTING_SRC%\yr_scripting_api.cpp" "%SCRIPT_SRC%\yr_script_front.cpp" "%SCRIPT_SRC%\yr_script_check.cpp" "%SCRIPTING_SRC%\yr_scripting_emit.cpp" "%SCRIPTING_SRC%\yr_scripting_lsp.cpp" "%SCRIPTING_SRC%\yr_scripting_project.cpp" "%SCRIPTING_SRC%\yr_scripting_stub.cpp" "%TOOLOUT%\deps\*.obj" || exit /b 1
set "TOOL=%TOOLOUT%\yr_scripting.exe"
set "UNITS=%~dp0units"
set "UOUT=%OUT%\units"
if exist "%UOUT%\" rmdir /s /q "%UOUT%"
"%TOOL%" --stub --clang "%CLANG%" --name math --out "%UOUT%\stubs\math.yrstub" --spell-root "%ROOT%\src" -I "%ROOT%\src" -I "%ROOT%\src\core" -D YR_PLATFORM_WINDOWS -D YR_USE_D3D11 --headers "%ROOT%\src\math\yr_math.h" || exit /b 1
"%TOOL%" --stub --clang "%CLANG%" --name scene --out "%UOUT%\stubs\scene.yrstub" --spell-root "%ROOT%\src" -I "%ROOT%\src" -I "%ROOT%\src\core" -D YR_PLATFORM_WINDOWS -D YR_USE_D3D11 --headers "%ROOT%\src\scene\yr_stage_scene.h" "%ROOT%\src\scene\yr_stage_scene2d.h" "%ROOT%\src\core\yr_transform.h" "%ROOT%\src\scene\yr_scene.h" || exit /b 1
"%TOOL%" --stub --clang "%CLANG%" --name probe --out "%UOUT%\stubs\probe.yrstub" --spell-root "%~dp0." -I "%ROOT%\src" -I "%ROOT%\src\core" -D YR_PLATFORM_WINDOWS --headers "%~dp0probe.h" || exit /b 1
"%TOOL%" --project "%UNITS%\project.yrproject" --unit diff --out "%UOUT%\diff" --stamp "%UOUT%\diff\yrs.stamp" --stub "%UOUT%\stubs\math.yrstub" --stub "%UOUT%\stubs\scene.yrstub" --stub "%UOUT%\stubs\probe.yrstub" || exit /b 1

rem 2) the test: the baked unit + the interpreter (FRONT_SRC) + tables
if not exist "%OUT%\test\" mkdir "%OUT%\test"
cl %FLAGS% /MP /Fe:"%OUT%\test\test_script_diff.exe" /Fo:"%OUT%\test\\" /Fd:"%OUT%\test\\" /DYR_SCRIPT_RELOAD=1 /I"%ROOT%\src" /I"%ROOT%\src\core" /I"%~dp0." /I"%FRONT_SRC%" /I"%UOUT%\diff" "%~dp0test_script_diff.cpp" "%UOUT%\diff\*.cpp" "%FRONT_SRC%\yr_script_runtime.cpp" "%FRONT_SRC%\yr_script_bundle.cpp" "%FRONT_SRC%\yr_script_compiler.cpp" "%FRONT_SRC%\yr_script_front.cpp" "%FRONT_SRC%\yr_script_check.cpp" "%FRONT_SRC%\yr_script_vm.cpp" "%FRONT_SRC%\yr_script_api.cpp" "%FRONT_SRC%\yr_script_api_core.cpp" "%SCRIPT_SRC%\gen\yr_script_api_time.cpp" "%SCRIPT_SRC%\gen\yr_script_api_math.cpp" "%SCRIPT_SRC%\gen\yr_script_api_log.cpp" "%SCRIPT_SRC%\gen\yr_script_api_scene.cpp" "%OUT%\deps\*.obj" || exit /b 1
rem YR_NO_RUN: build only
if defined YR_NO_RUN exit /b 0
"%OUT%\test\test_script_diff.exe" "%UNITS%\diff"
exit /b %ERRORLEVEL%
