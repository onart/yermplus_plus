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
rem J2: test_stage_scene (built-in parts) links the scene sources and a fake graphics backend
rem (fake_gfx.cpp). Scene/math/transform objs are built once into deps_scene. SCENE_SRC is the
rem directory of yr_stage_scene.cpp (mutation copies), default src\scene.

set "ROOT=%~dp0..\..\.."
for %%I in ("%ROOT%") do set "ROOT=%%~fI"
set "MODE=%~1"
if "%MODE%"=="" set "MODE=release"
set "OUT=%ROOT%\build\unit\stage\%MODE%"
if "%STAGE_SRC%"=="" set "STAGE_SRC=%ROOT%\src\core"
if "%SCENE_SRC%"=="" set "SCENE_SRC=%ROOT%\src\scene"

rem vcvars once: skip when the caller already ran it (mutation runner).
if defined VCToolsInstallDir goto :have_vc
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`call "%VSWHERE%" -latest -property installationPath`) do set "VS=%%i"
rem vcvars itself looks for vswhere on PATH and prints a harmless error when it is not there.
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul 2>nul || exit /b 1
:have_vc

set "FLAGS=/nologo /std:c++17 /utf-8 /W4 /permissive- /EHs-c- /D_HAS_EXCEPTIONS=0 /DNDEBUG /DYR_PLATFORM_WINDOWS /DYR_INTERNAL /DYR_LIGHT2D /D_CRT_SECURE_NO_WARNINGS /I%ROOT%\externals"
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
    cl %FLAGS% /MP /c /Fo:"%OUT%\deps\\" /Fd:"%OUT%\deps\\" "%ROOT%\src\core\yr_generic_update.cpp" "%ROOT%\src\core\yr_update.cpp" "%ROOT%\src\core\yr_frame_stats.cpp" "%ROOT%\src\core\yr_asset_manager.cpp" "%ROOT%\src\core\yr_device_lost.cpp" "%ROOT%\src\core\yr_thread_pool.cpp" "%ROOT%\src\core\yr_shared_ptr.cpp" "%ROOT%\src\core\yr_system.cpp" "%ROOT%\src\platform\yr_file.cpp" "%ROOT%\src\platform\yr_file_std.cpp" "%ROOT%\src\core\yr_log.cpp" "%ROOT%\src\core\yr_published.cpp" "%ROOT%\src\core\yr_map.cpp" "%ROOT%\src\core\yr_hash_map.cpp" "%ROOT%\src\core\yr_deque.cpp" "%ROOT%\src\core\yr_time.cpp" "%ROOT%\src\core\yr_mutex.cpp" || exit /b 1
    echo done> "%OUT%\deps\done.txt"
)

set "FAILED=0"
for %%C in (1 0) do (
    if not exist "%OUT%\check%%C\" mkdir "%OUT%\check%%C"
    cl %FLAGS% /MP /DYR_STAGE_REF_CHECK=%%C /Fe:"%OUT%\check%%C\test_stage.exe" /Fo:"%OUT%\check%%C\\" /Fd:"%OUT%\check%%C\\" /I"%STAGE_SRC%" /I"%ROOT%\src\core" "%~dp0test_stage.cpp" "%STAGE_SRC%\yr_stage_record.cpp" "%STAGE_SRC%\yr_stage.cpp" "%ROOT%\src\core\yr_json.cpp" "%ROOT%\src\core\yr_array.cpp" "%ROOT%\src\core\yr_string.cpp" "%OUT%\deps\*.obj" || exit /b 1
    "%OUT%\check%%C\test_stage.exe" || set "FAILED=1"
)

rem T2 (spec-17): stage edit API, node ids, editing marker, UI hints.
if not exist "%OUT%\edit\" mkdir "%OUT%\edit"
cl %FLAGS% /MP /Fe:"%OUT%\edit\test_stage_edit.exe" /Fo:"%OUT%\edit\\" /Fd:"%OUT%\edit\\" /I"%STAGE_SRC%" /I"%ROOT%\src\core" "%~dp0test_stage_edit.cpp" "%STAGE_SRC%\yr_stage_record.cpp" "%STAGE_SRC%\yr_stage.cpp" "%ROOT%\src\core\yr_json.cpp" "%ROOT%\src\core\yr_array.cpp" "%ROOT%\src\core\yr_string.cpp" "%OUT%\deps\*.obj" || exit /b 1
"%OUT%\edit\test_stage_edit.exe" || set "FAILED=1"

rem Built-in parts. The scene headers need a backend macro (clip convention); D3D11 is arbitrary.
set "SFLAGS=%FLAGS% /DYR_USE_D3D11"
if not exist "%OUT%\deps_scene\done.txt" (
    if not exist "%OUT%\deps_scene\" mkdir "%OUT%\deps_scene"
    cl %SFLAGS% /MP /c /Fo:"%OUT%\deps_scene\\" /Fd:"%OUT%\deps_scene\\" "%ROOT%\src\scene\yr_scene.cpp" "%ROOT%\src\scene\yr_scene2d.cpp" "%ROOT%\src\scene\yr_scene_accel.cpp" "%ROOT%\src\scene\yr_scene_occluder.cpp" "%ROOT%\src\scene\yr_shadow_map.cpp" "%ROOT%\src\scene\yr_material.cpp" "%ROOT%\src\scene\yr_occlusion.cpp" "%ROOT%\src\scene\yr_cluster.cpp" "%ROOT%\src\core\yr_exec_graph.cpp" "%ROOT%\src\core\yr_transform.cpp" "%ROOT%\src\core\yr_ticket_vector.cpp" "%ROOT%\src\core\yr_mesh_asset.cpp" "%ROOT%\src\core\yr_vertex_layout.cpp" "%ROOT%\src\core\yr_model_asset.cpp" "%ROOT%\src\math\yr_volume.cpp" "%ROOT%\src\math\yr_projection.cpp" "%ROOT%\src\math\yr_math.cpp" "%~dp0fake_gfx.cpp" || exit /b 1
    echo done> "%OUT%\deps_scene\done.txt"
)
if not exist "%OUT%\scene\" mkdir "%OUT%\scene"
cl %SFLAGS% /MP /Fe:"%OUT%\scene\test_stage_scene.exe" /Fo:"%OUT%\scene\\" /Fd:"%OUT%\scene\\" /I"%STAGE_SRC%" /I"%ROOT%\src\core" /I"%ROOT%\src\scene" "%~dp0test_stage_scene.cpp" "%SCENE_SRC%\yr_stage_scene.cpp" "%SCENE_SRC%\yr_animator3d.cpp" "%~dp0fake_skinning.cpp" "%SCENE_SRC%\yr_anim_clip.cpp" "%SCENE_SRC%\yr_timeline.cpp" "%STAGE_SRC%\yr_stage_record.cpp" "%STAGE_SRC%\yr_stage.cpp" "%ROOT%\src\core\yr_json.cpp" "%ROOT%\src\core\yr_array.cpp" "%ROOT%\src\core\yr_string.cpp" "%OUT%\deps\*.obj" "%OUT%\deps_scene\*.obj" || exit /b 1
"%OUT%\scene\test_stage_scene.exe" || set "FAILED=1"

rem J2D-1/J2D-2 (spec-53): 2D built-in parts (Transform2D, draw parts, Camera2D, 2D material field and pair cache, mixed 2D/3D stage).
rem The 2D material member functions come from fake_sprite.cpp, batches/renderers/texture/font from fake_draw2d.cpp (their real sources
rem need baked shader headers, basisu or a GPU). SCENE_SRC also holds yr_stage_scene2d.cpp.
if not exist "%OUT%\scene2d\" mkdir "%OUT%\scene2d"
cl %SFLAGS% /MP /Fe:"%OUT%\scene2d\test_stage_scene2d.exe" /Fo:"%OUT%\scene2d\\" /Fd:"%OUT%\scene2d\\" /I"%STAGE_SRC%" /I"%ROOT%\src\core" /I"%ROOT%\src\scene" "%~dp0test_stage_scene2d.cpp" "%~dp0fake_sprite.cpp" "%~dp0fake_draw2d.cpp" "%SCENE_SRC%\yr_stage_scene2d.cpp" "%ROOT%\src\scene\yr_sprite_sheet.cpp" "%ROOT%\src\scene\yr_sprite_anim.cpp" "%ROOT%\src\scene\yr_sprite_anim_renderer.cpp" "%ROOT%\src\scene\yr_tile_map_data.cpp" "%ROOT%\src\scene\yr_camera_rig2d.cpp" "%ROOT%\src\scene\yr_gradient2d.cpp" "%ROOT%\src\scene\yr_mask2d.cpp" "%ROOT%\src\font\yr_text_layout.cpp" "%SCENE_SRC%\yr_material2d_asset.cpp" "%SCENE_SRC%\yr_stage_scene.cpp" "%STAGE_SRC%\yr_stage_record.cpp" "%STAGE_SRC%\yr_stage.cpp" "%ROOT%\src\core\yr_json.cpp" "%ROOT%\src\core\yr_array.cpp" "%ROOT%\src\core\yr_string.cpp" "%OUT%\deps\*.obj" "%OUT%\deps_scene\*.obj" || exit /b 1
"%OUT%\scene2d\test_stage_scene2d.exe" || set "FAILED=1"
exit /b %FAILED%
