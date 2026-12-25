@echo off
setlocal
rem 3D physics CPU unit test, no GPU: the Jolt intake checks (spec-59 PJ1: coordinate signs, filter bits, determinism hash, step timing)
rem and the engine layer (PJ2: PhysicsWorld3D, RigidBody3D, the five colliders, queries, events, debug draw into a fake DebugDraw3D;
rem PJ3: mesh colliders from an in-memory pack, height fields, build times; PJ4: one-way platforms, pass-through, CharacterController3D).
rem Calls MSVC directly, separate from the engine targets. Jolt (externals/jolt/Jolt) is compiled once per variant into deps_jolt.
rem The Jolt defines match cmake/YrExternals.cmake (ObjectLayer 64 bits, debug renderer, SSE4.2, no AVX/FMA, cross platform deterministic).
rem The stage context and the fake graphics front come from tests/unit/stage (fake_gfx), the debug draw front from fake_draw3d.cpp.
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

set "STAGE_DIR=%ROOT%\tests\unit\stage"
set "JDEFS=/DJPH_OBJECT_LAYER_BITS=64 /DJPH_DEBUG_RENDERER /DJPH_USE_SSE4_1 /DJPH_USE_SSE4_2"
if not "%MODE%"=="nodet" set "JDEFS=%JDEFS% /DJPH_CROSS_PLATFORM_DETERMINISTIC"
set "COMMON=/nologo /std:c++17 /utf-8 /permissive- /EHs-c- /D_HAS_EXCEPTIONS=0 /DNDEBUG /D_CRT_SECURE_NO_WARNINGS %JDEFS% /I%JOLT%"
set "FLAGS=%COMMON% /W4 /DYR_PLATFORM_WINDOWS /DYR_INTERNAL /DYR_USE_D3D11 /DYR_PHYSICS3D /wd4127 /I%ROOT%\externals"
set "JFLAGS=%COMMON% /GR- /W0"
set "CFLAGS=/nologo /W0 /DNDEBUG /DZSTD_DISABLE_ASM /DZSTD_LEGACY_SUPPORT=0 /I%ROOT%\externals"
if "%MODE%"=="asan" (
    set "FLAGS=%FLAGS% /O1 /MT /Zi /fsanitize=address"
    set "JFLAGS=%JFLAGS% /O1 /MT /Zi /fsanitize=address"
    set "CFLAGS=%CFLAGS% /O1 /MT /Zi /fsanitize=address"
) else (
    set "FLAGS=%FLAGS% /O2 /MT"
    set "JFLAGS=%JFLAGS% /O2 /MT"
    set "CFLAGS=%CFLAGS% /O2 /MT"
)

if not exist "%OUT%\deps\done.txt" (
    if not exist "%OUT%\deps\" mkdir "%OUT%\deps"
    cl %CFLAGS% /MP /c /Fo:"%OUT%\deps\\" /Fd:"%OUT%\deps\\" "%ROOT%\externals\zstd\common\*.c" "%ROOT%\externals\zstd\decompress\*.c" "%ROOT%\externals\lz4\lz4.c" || exit /b 1
    cl %FLAGS% /MP /c /Fo:"%OUT%\deps\\" /Fd:"%OUT%\deps\\" "%ROOT%\src\core\yr_generic_update.cpp" "%ROOT%\src\core\yr_update.cpp" "%ROOT%\src\core\yr_frame_stats.cpp" "%ROOT%\src\core\yr_asset_manager.cpp" "%ROOT%\src\core\yr_device_lost.cpp" "%ROOT%\src\core\yr_thread_pool.cpp" "%ROOT%\src\core\yr_shared_ptr.cpp" "%ROOT%\src\core\yr_system.cpp" "%ROOT%\src\platform\yr_file.cpp" "%ROOT%\src\platform\yr_file_std.cpp" "%ROOT%\src\core\yr_log.cpp" "%ROOT%\src\core\yr_published.cpp" "%ROOT%\src\core\yr_map.cpp" "%ROOT%\src\core\yr_hash_map.cpp" "%ROOT%\src\core\yr_deque.cpp" "%ROOT%\src\core\yr_time.cpp" "%ROOT%\src\core\yr_mutex.cpp" "%ROOT%\src\scene\yr_scene.cpp" "%ROOT%\src\scene\yr_material.cpp" "%ROOT%\src\scene\yr_occlusion.cpp" "%ROOT%\src\scene\yr_cluster.cpp" "%ROOT%\src\core\yr_exec_graph.cpp" "%ROOT%\src\core\yr_transform.cpp" "%ROOT%\src\core\yr_ticket_vector.cpp" "%ROOT%\src\core\yr_mesh_asset.cpp" "%ROOT%\src\core\yr_vertex_layout.cpp" "%ROOT%\src\core\yr_model_asset.cpp" "%ROOT%\src\math\yr_volume.cpp" "%ROOT%\src\math\yr_projection.cpp" "%ROOT%\src\math\yr_math.cpp" "%STAGE_DIR%\fake_gfx.cpp" "%ROOT%\src\scene\yr_stage_scene.cpp" "%ROOT%\src\core\yr_stage_record.cpp" "%ROOT%\src\core\yr_stage.cpp" "%ROOT%\src\core\yr_json.cpp" "%ROOT%\src\core\yr_array.cpp" "%ROOT%\src\core\yr_string.cpp" || exit /b 1
    echo done> "%OUT%\deps\done.txt"
)
rem done64.txt: the PJ2 defines (64 bit object layer, debug renderer); an older deps_jolt with done.txt is rebuilt.
if not exist "%OUT%\deps_jolt\done64.txt" (
    if exist "%OUT%\deps_jolt\" rmdir /s /q "%OUT%\deps_jolt"
    if not exist "%OUT%\deps_jolt\" mkdir "%OUT%\deps_jolt"
    rem Every Jolt source but the GPU compute back ends (DX12, VK, MTL, CPU), which the engine build turns off too.
    (for /r "%JOLT%\Jolt" %%F in (*.cpp) do (
        echo %%F | findstr /i /c:"\Compute\DX12\" /c:"\Compute\VK\" /c:"\Compute\MTL\" /c:"\Compute\CPU\" >nul || echo "%%F"
    )) > "%OUT%\deps_jolt\sources.rsp"
    rem Objects are named after their source; Jolt has no two sources with one name.
    cl %JFLAGS% /MP /c /Fo:"%OUT%\deps_jolt\\" /Fd:"%OUT%\deps_jolt\\" @"%OUT%\deps_jolt\sources.rsp" || exit /b 1
    echo done> "%OUT%\deps_jolt\done64.txt"
)

if not exist "%OUT%\test\" mkdir "%OUT%\test"
cl %FLAGS% /MP /Fe:"%OUT%\test\test_physics3d.exe" /Fo:"%OUT%\test\\" /Fd:"%OUT%\test\\" "%~dp0test_physics3d.cpp" "%~dp0test_physics3d_world.cpp" "%~dp0fake_draw3d.cpp" "%ROOT%\src\physics\yr_physics_world3d.cpp" "%ROOT%\src\physics\yr_physics_parts3d.cpp" "%OUT%\deps\*.obj" "%OUT%\deps_jolt\*.obj" || exit /b 1
if defined NORUN exit /b 0
"%OUT%\test\test_physics3d.exe"
exit /b %ERRORLEVEL%
