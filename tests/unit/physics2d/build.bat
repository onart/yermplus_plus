@echo off
setlocal
rem 2D physics context (spec-52 PH2, src/physics: PhysicsWorld2D, RigidBody2D, the five colliders) CPU unit test, no GPU.
rem Calls MSVC directly, separate from the engine targets. Box2D (externals/box2d/src) is compiled as C once into deps_box2d.
rem The 2D stage context and the fake graphics / 2D draw front come from tests/unit/stage (fake_gfx, fake_sprite, fake_draw2d).
rem   build.bat           NDEBUG /O2 /MT, then run
rem   build.bat asan      /fsanitize=address, then run
rem   build.bat mut       like release; used by the mutation runner with PHYS_SRC set
rem Set NORUN=1 to build without running.
rem Set PHYS_SRC to compile the physics sources from another directory (mutation copies).
rem Box2D keeps its asserts on (B2_ENABLE_ASSERT) so a value our layer let through would stop the run.

set "ROOT=%~dp0..\..\.."
for %%I in ("%ROOT%") do set "ROOT=%%~fI"
set "MODE=%~1"
if "%MODE%"=="" set "MODE=release"
set "OUT=%ROOT%\build\unit\physics2d\%MODE%"
if "%PHYS_SRC%"=="" set "PHYS_SRC=%ROOT%\src\physics"
set "STAGE_DIR=%ROOT%\tests\unit\stage"

rem vcvars once: skip when the caller already ran it.
if defined VCToolsInstallDir goto :have_vc
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`call "%VSWHERE%" -latest -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul 2>nul || exit /b 1
:have_vc

set "FLAGS=/nologo /std:c++17 /utf-8 /W4 /permissive- /EHs-c- /D_HAS_EXCEPTIONS=0 /DNDEBUG /DYR_PLATFORM_WINDOWS /DYR_INTERNAL /DYR_LIGHT2D /DYR_USE_D3D11 /DYR_PHYSICS2D /D_CRT_SECURE_NO_WARNINGS /I%ROOT%\externals /I%ROOT%\externals\box2d\include /DB2_MAX_WORLDS=16"
set "CFLAGS=/nologo /W0 /DNDEBUG /DZSTD_DISABLE_ASM /DZSTD_LEGACY_SUPPORT=0 /I%ROOT%\externals"
set "BFLAGS=/nologo /W0 /std:c17 /TC /utf-8 /DNDEBUG /DB2_ENABLE_ASSERT /DB2_MAX_WORLDS=16 /I%ROOT%\externals\box2d\include /I%ROOT%\externals\box2d\src"
if "%MODE%"=="mut" set "MODE_FLAGS=release"
if "%MODE%"=="release" set "MODE_FLAGS=release"
if "%MODE_FLAGS%"=="release" (
    set "FLAGS=%FLAGS% /O2 /MT"
    set "CFLAGS=%CFLAGS% /O2 /MT"
    set "BFLAGS=%BFLAGS% /O2 /MT"
)
if "%MODE%"=="asan" (
    set "FLAGS=%FLAGS% /O1 /MT /Zi /fsanitize=address"
    set "CFLAGS=%CFLAGS% /O1 /MT /Zi /fsanitize=address"
    set "BFLAGS=%BFLAGS% /O1 /MT /Zi /fsanitize=address"
)

if not exist "%OUT%\deps\done.txt" (
    if not exist "%OUT%\deps\" mkdir "%OUT%\deps"
    cl %CFLAGS% /MP /c /Fo:"%OUT%\deps\\" /Fd:"%OUT%\deps\\" "%ROOT%\externals\zstd\common\*.c" "%ROOT%\externals\zstd\decompress\*.c" "%ROOT%\externals\lz4\lz4.c" || exit /b 1
    cl %FLAGS% /MP /c /Fo:"%OUT%\deps\\" /Fd:"%OUT%\deps\\" "%ROOT%\src\core\yr_generic_update.cpp" "%ROOT%\src\core\yr_update.cpp" "%ROOT%\src\core\yr_frame_stats.cpp" "%ROOT%\src\core\yr_asset_manager.cpp" "%ROOT%\src\core\yr_device_lost.cpp" "%ROOT%\src\core\yr_thread_pool.cpp" "%ROOT%\src\core\yr_shared_ptr.cpp" "%ROOT%\src\core\yr_system.cpp" "%ROOT%\src\platform\yr_file.cpp" "%ROOT%\src\platform\yr_file_std.cpp" "%ROOT%\src\core\yr_log.cpp" "%ROOT%\src\core\yr_published.cpp" "%ROOT%\src\core\yr_map.cpp" "%ROOT%\src\core\yr_hash_map.cpp" "%ROOT%\src\core\yr_deque.cpp" "%ROOT%\src\core\yr_time.cpp" "%ROOT%\src\core\yr_mutex.cpp" "%ROOT%\src\scene\yr_scene.cpp" "%ROOT%\src\scene\yr_material.cpp" "%ROOT%\src\scene\yr_occlusion.cpp" "%ROOT%\src\scene\yr_cluster.cpp" "%ROOT%\src\core\yr_exec_graph.cpp" "%ROOT%\src\core\yr_transform.cpp" "%ROOT%\src\core\yr_ticket_vector.cpp" "%ROOT%\src\core\yr_mesh_asset.cpp" "%ROOT%\src\core\yr_vertex_layout.cpp" "%ROOT%\src\core\yr_model_asset.cpp" "%ROOT%\src\math\yr_volume.cpp" "%ROOT%\src\math\yr_projection.cpp" "%ROOT%\src\math\yr_math.cpp" "%STAGE_DIR%\fake_gfx.cpp" "%STAGE_DIR%\fake_sprite.cpp" "%STAGE_DIR%\fake_draw2d.cpp" "%ROOT%\src\scene\yr_stage_scene2d.cpp" "%ROOT%\src\scene\yr_sprite_sheet.cpp" "%ROOT%\src\scene\yr_sprite_anim.cpp" "%ROOT%\src\scene\yr_sprite_anim_renderer.cpp" "%ROOT%\src\scene\yr_tile_map_data.cpp" "%ROOT%\src\scene\yr_camera_rig2d.cpp" "%ROOT%\src\scene\yr_gradient2d.cpp" "%ROOT%\src\scene\yr_mask2d.cpp" "%ROOT%\src\font\yr_text_layout.cpp" "%ROOT%\src\scene\yr_material2d_asset.cpp" "%ROOT%\src\scene\yr_stage_scene.cpp" "%ROOT%\src\core\yr_stage_record.cpp" "%ROOT%\src\core\yr_stage.cpp" "%ROOT%\src\core\yr_json.cpp" "%ROOT%\src\core\yr_array.cpp" "%ROOT%\src\core\yr_string.cpp" || exit /b 1
    echo done> "%OUT%\deps\done.txt"
)
if not exist "%OUT%\deps_box2d\done.txt" (
    if not exist "%OUT%\deps_box2d\" mkdir "%OUT%\deps_box2d"
    rem Every source but the AVX2 contact solver, which needs /arch:AVX2 (Box2D's own CMakeLists sets it on that file only).
    (for %%F in ("%ROOT%\externals\box2d\src\*.c") do if /i not "%%~nF"=="contact_solver_w8" echo "%%F") > "%OUT%\deps_box2d\sources.rsp"
    cl %BFLAGS% /MP /c /Fo:"%OUT%\deps_box2d\\" /Fd:"%OUT%\deps_box2d\\" @"%OUT%\deps_box2d\sources.rsp" || exit /b 1
    cl %BFLAGS% /arch:AVX2 /c /Fo:"%OUT%\deps_box2d\contact_solver_w8.obj" /Fd:"%OUT%\deps_box2d\\" "%ROOT%\externals\box2d\src\contact_solver_w8.c" || exit /b 1
    echo done> "%OUT%\deps_box2d\done.txt"
)

if not exist "%OUT%\test\" mkdir "%OUT%\test"
cl %FLAGS% /MP /Fe:"%OUT%\test\test_physics2d.exe" /Fo:"%OUT%\test\\" /Fd:"%OUT%\test\\" "%~dp0test_physics2d.cpp" "%PHYS_SRC%\yr_physics_world2d.cpp" "%PHYS_SRC%\yr_physics_parts2d.cpp" "%OUT%\deps\*.obj" "%OUT%\deps_box2d\*.obj" || exit /b 1
if defined NORUN exit /b 0
"%OUT%\test\test_physics2d.exe"
exit /b %ERRORLEVEL%
