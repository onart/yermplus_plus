@echo off
setlocal
rem Bake vs interpret speed (spec-51 JR6e, measure only: no target). Calls MSVC directly, separate from the engine targets.
rem   build.bat           NDEBUG build, then run
rem   build.bat asan      same with /fsanitize=address (only to see it runs clean: times mean nothing)
rem   build.bat clang     clang-cl from the VS install for engine, interpreter and baked unit (computed goto dispatch, spec-57 JO4), then run
rem   build.bat ndk       Android NDK clang++ aarch64: build only (the generator still runs on this PC). Run on the device with adb
rem                       under yr_gpulock --lock-name yerm_gpu_android_<serial>: push test_script_perf and units\diff as units to /data/local/tmp/yr_scriptperf/, run it there
rem   build.bat web       emscripten em++ (EMSDK) to a node script (-sNODERAWFS: reads the host files), then run it with emsdk's node
rem The cross builds take the std file path (ndk: YR_PLATFORM_LINUX, web: YR_PLATFORM_WEB; log to stdout), the same D3D11 clip macro as on PC; no YR_SCRIPT_RELOAD (a shipped game has none).
rem FRONT_SRC (default src\script) is where the interpreter sources come from (a mutation runner may point it at a mutated copy).
rem The corpus is unit/scriptdiff's (tests\unit\scriptdiff\units\diff, its probe.h): the generator bakes it into C++ linked into the test,
rem and the test loads the same sources as an interpreted unit. Per part type it places N entities (Transform + that part) each way and
rem takes the median update time; the table gives the interpreted / baked ratio per part (YR_PERF_N, default 2000).
rem No GPU: the graphics front functions come from tests\unit\stage\fake_gfx.cpp. Engine objs are built once into deps.

set "ROOT=%~dp0..\..\.."
for %%I in ("%ROOT%") do set "ROOT=%%~fI"
set "MODE=%~1"
if "%MODE%"=="" set "MODE=release"
set "CROSS="
if "%MODE%"=="ndk" set "CROSS=1"
if "%MODE%"=="web" set "CROSS=1"
set "OUT=%ROOT%\build\unit\scriptperf\%MODE%"
if "%FRONT_SRC%"=="" set "FRONT_SRC=%ROOT%\src\script"
set "SCRIPT_SRC=%ROOT%\src\script"
set "SCRIPTING_SRC=%ROOT%\tools\yr_scripting"

if defined VCToolsInstallDir goto :have_vc
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`call "%VSWHERE%" -latest -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul 2>nul || exit /b 1
:have_vc

rem The scene headers need a backend macro (clip convention); D3D11 is arbitrary (same as unit/scriptapi).
set "FLAGS=/nologo /std:c++17 /utf-8 /W4 /permissive- /EHs-c- /D_HAS_EXCEPTIONS=0 /DNDEBUG /DYR_PLATFORM_WINDOWS /DYR_INTERNAL /DYR_LIGHT2D /DYR_USE_D3D11 /D_CRT_SECURE_NO_WARNINGS /wd4324 /I%ROOT%\externals"
set "CFLAGS=/nologo /W0 /DNDEBUG /DZSTD_DISABLE_ASM /DZSTD_LEGACY_SUPPORT=0 /I%ROOT%\externals"
set "TFLAGS=/nologo /std:c++17 /utf-8 /W4 /permissive- /EHs-c- /D_HAS_EXCEPTIONS=0 /DNDEBUG /D_CRT_SECURE_NO_WARNINGS /wd4324 /O2 /MT /I%ROOT%\externals"
if "%MODE%"=="release" (
    set "FLAGS=%FLAGS% /O2 /MT"
    set "CFLAGS=%CFLAGS% /O2 /MT"
)
set "CC=cl"
if "%MODE%"=="clang" (
    set "CC=%VCINSTALLDIR%Tools\Llvm\x64\bin\clang-cl.exe"
    set "FLAGS=%FLAGS% /O2 /MT"
    set "CFLAGS=%CFLAGS% /O2 /MT"
)
if "%MODE%"=="asan" (
    set "FLAGS=%FLAGS% /O1 /MT /Zi /fsanitize=address"
    set "CFLAGS=%CFLAGS% /O1 /MT /Zi /fsanitize=address"
)

set DEPC="%ROOT%\externals\zstd\common\*.c" "%ROOT%\externals\zstd\decompress\*.c" "%ROOT%\externals\lz4\lz4.c" "%ROOT%\externals\monocypher\monocypher.c" "%ROOT%\externals\monocypher\monocypher-ed25519.c"
set DEPCPP="%ROOT%\src\core\yr_generic_update.cpp" "%ROOT%\src\core\yr_update.cpp" "%ROOT%\src\core\yr_frame_stats.cpp" "%ROOT%\src\core\yr_soft_manager.cpp" "%ROOT%\src\core\yr_asset_manager.cpp" "%ROOT%\src\core\yr_device_lost.cpp" "%ROOT%\src\core\yr_thread_pool.cpp" "%ROOT%\src\core\yr_shared_ptr.cpp" "%ROOT%\src\core\yr_system.cpp" "%ROOT%\src\platform\yr_file.cpp" "%ROOT%\src\platform\yr_file_std.cpp" "%ROOT%\src\core\yr_log.cpp" "%ROOT%\src\core\yr_published.cpp" "%ROOT%\src\core\yr_map.cpp" "%ROOT%\src\core\yr_hash_map.cpp" "%ROOT%\src\core\yr_deque.cpp" "%ROOT%\src\core\yr_time.cpp" "%ROOT%\src\core\yr_mutex.cpp" "%ROOT%\src\core\yr_json.cpp" "%ROOT%\src\core\yr_array.cpp" "%ROOT%\src\core\yr_string.cpp" "%ROOT%\src\core\yr_stage_record.cpp" "%ROOT%\src\core\yr_stage.cpp" "%ROOT%\src\scene\yr_stage_scene.cpp" "%ROOT%\src\scene\yr_scene.cpp" "%ROOT%\src\scene\yr_material.cpp" "%ROOT%\src\scene\yr_occlusion.cpp" "%ROOT%\src\scene\yr_cluster.cpp" "%ROOT%\src\core\yr_exec_graph.cpp" "%ROOT%\src\core\yr_transform.cpp" "%ROOT%\src\core\yr_ticket_vector.cpp" "%ROOT%\src\core\yr_mesh_asset.cpp" "%ROOT%\src\core\yr_vertex_layout.cpp" "%ROOT%\src\core\yr_model_asset.cpp" "%ROOT%\src\math\yr_volume.cpp" "%ROOT%\src\math\yr_projection.cpp" "%ROOT%\src\math\yr_math.cpp" "%ROOT%\tests\unit\stage\fake_gfx.cpp" "%ROOT%\tests\unit\stage\fake_sprite.cpp" "%ROOT%\tests\unit\stage\fake_draw2d.cpp" "%ROOT%\src\scene\yr_stage_scene2d.cpp" "%ROOT%\src\scene\yr_sprite_sheet.cpp" "%ROOT%\src\scene\yr_sprite_anim.cpp" "%ROOT%\src\scene\yr_sprite_anim_renderer.cpp" "%ROOT%\src\scene\yr_tile_map_data.cpp" "%ROOT%\src\scene\yr_camera_rig2d.cpp" "%ROOT%\src\scene\yr_gradient2d.cpp" "%ROOT%\src\scene\yr_mask2d.cpp" "%ROOT%\src\font\yr_text_layout.cpp" "%ROOT%\src\scene\yr_material2d_asset.cpp"
if not defined CROSS if not exist "%OUT%\deps\done.txt" (
    if not exist "%OUT%\deps\" mkdir "%OUT%\deps"
    "%CC%" %CFLAGS% /MP /c /Fo:"%OUT%\deps\\" /Fd:"%OUT%\deps\\" %DEPC% || exit /b 1
    "%CC%" %FLAGS% /MP /c /Fo:"%OUT%\deps\\" /Fd:"%OUT%\deps\\" %DEPCPP% || exit /b 1
    echo done> "%OUT%\deps\done.txt"
)

rem 1) generator (always release, tools\yr_scripting) and stubs from the real clang-cl
set "CLANG=%YR_SCRIPTING_CLANG%"
if "%CLANG%"=="" set "CLANG=%VCINSTALLDIR%Tools\Llvm\x64\bin\clang-cl.exe"
if not exist "%CLANG%" (
    echo [scriptperf] no clang-cl: %CLANG%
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
set "UNITS=%~dp0..\scriptdiff\units"
set "UOUT=%OUT%\units"
if exist "%UOUT%\" rmdir /s /q "%UOUT%"
"%TOOL%" --stub --clang "%CLANG%" --name math --out "%UOUT%\stubs\math.yrstub" --spell-root "%ROOT%\src" -I "%ROOT%\src" -I "%ROOT%\src\core" -D YR_PLATFORM_WINDOWS -D YR_USE_D3D11 --headers "%ROOT%\src\math\yr_math.h" || exit /b 1
"%TOOL%" --stub --clang "%CLANG%" --name scene --out "%UOUT%\stubs\scene.yrstub" --spell-root "%ROOT%\src" -I "%ROOT%\src" -I "%ROOT%\src\core" -D YR_PLATFORM_WINDOWS -D YR_USE_D3D11 --headers "%ROOT%\src\scene\yr_stage_scene.h" "%ROOT%\src\scene\yr_stage_scene2d.h" "%ROOT%\src\core\yr_transform.h" "%ROOT%\src\scene\yr_scene.h" || exit /b 1
"%TOOL%" --stub --clang "%CLANG%" --name probe --out "%UOUT%\stubs\probe.yrstub" --spell-root "%~dp0..\scriptdiff" -I "%ROOT%\src" -I "%ROOT%\src\core" -D YR_PLATFORM_WINDOWS --headers "%~dp0..\scriptdiff\probe.h" || exit /b 1
"%TOOL%" --project "%UNITS%\project.yrproject" --unit diff --out "%UOUT%\diff" --stamp "%UOUT%\diff\yrs.stamp" --stub "%UOUT%\stubs\math.yrstub" --stub "%UOUT%\stubs\scene.yrstub" --stub "%UOUT%\stubs\probe.yrstub" || exit /b 1

rem 2) the test: the baked unit + the interpreter (FRONT_SRC) + tables
set "GENSRC=%UOUT%\diff\*.yrs.reg.cpp"
set "BODYSRC=%UOUT%\diff\*.yrs.cpp"
set SCRIPTSRC="%FRONT_SRC%\yr_script_runtime.cpp" "%FRONT_SRC%\yr_script_bundle.cpp" "%FRONT_SRC%\yr_script_compiler.cpp" "%FRONT_SRC%\yr_script_front.cpp" "%FRONT_SRC%\yr_script_check.cpp" "%FRONT_SRC%\yr_script_vm.cpp" "%FRONT_SRC%\yr_script_vm_run.cpp" "%FRONT_SRC%\yr_script_api.cpp" "%FRONT_SRC%\yr_script_api_core.cpp" "%SCRIPT_SRC%\gen\yr_script_api_time.cpp" "%SCRIPT_SRC%\gen\yr_script_api_math.cpp" "%SCRIPT_SRC%\gen\yr_script_api_log.cpp" "%SCRIPT_SRC%\gen\yr_script_api_scene.cpp"
set TESTSRC="%~dp0test_script_perf.cpp" %SCRIPTSRC%
set "TESTINC=/I"%ROOT%\src" /I"%ROOT%\src\core" /I"%~dp0..\scriptdiff" /I"%FRONT_SRC%" /I"%UOUT%\diff""
if defined CROSS goto :cross
if not exist "%OUT%\test\" mkdir "%OUT%\test"
if not exist "%OUT%\stats\" mkdir "%OUT%\stats"
"%CC%" %FLAGS% /MP /Fe:"%OUT%\test\test_script_perf.exe" /Fo:"%OUT%\test\\" /Fd:"%OUT%\test\\" %TESTINC% %TESTSRC% "%GENSRC%" "%BODYSRC%" "%OUT%\deps\*.obj" || exit /b 1
rem Counting exe (spec-57 JO0): same sources with YR_SCRIPT_OPSTATS=1. Runs first and writes ops per update to YR_PERF_OPS;
rem the timing exe reads it and adds columns (hook, body, ops/ent, ns/op).
"%CC%" %FLAGS% /DYR_SCRIPT_OPSTATS=1 /MP /Fe:"%OUT%\stats\test_script_perf_stats.exe" /Fo:"%OUT%\stats\\" /Fd:"%OUT%\stats\\" %TESTINC% %TESTSRC% "%GENSRC%" "%BODYSRC%" "%OUT%\deps\*.obj" || exit /b 1
rem YR_NO_RUN: build only
if defined YR_NO_RUN exit /b 0
set "YR_PERF_OPS=%OUT%\stats\ops.txt"
if exist "%YR_PERF_OPS%" del "%YR_PERF_OPS%"
"%OUT%\stats\test_script_perf_stats.exe" "%UNITS%\diff" || exit /b 1
"%OUT%\test\test_script_perf.exe" "%UNITS%\diff"
exit /b %ERRORLEVEL%

:cross
rem Cross builds: the same sources through a response file (forward slashes), C sources apart (no -std=c++17 for C).
set "XOUT=%OUT%\x"
if exist "%XOUT%\" rmdir /s /q "%XOUT%"
mkdir "%XOUT%\obj"
set "XDEF=-O2 -fno-exceptions -w -DNDEBUG -DYR_INTERNAL -DYR_USE_D3D11 -D_CRT_SECURE_NO_WARNINGS -DZSTD_DISABLE_ASM -DZSTD_LEGACY_SUPPORT=0"
(for %%f in (%DEPC%) do echo "%%~f") > "%XOUT%\c.rsp"
(for %%f in (%DEPCPP% "%~dp0test_script_perf.cpp" "%GENSRC%") do echo "%%~f") > "%XOUT%\cpp.rsp"
(for %%f in ("%BODYSRC%" %SCRIPTSRC%) do echo "%%~f") > "%XOUT%\body.rsp"
(for %%f in (%TESTINC:/I=%) do echo -I"%%~f") > "%XOUT%\inc.rsp"
echo -I"%ROOT%\externals">> "%XOUT%\inc.rsp"
powershell -NoProfile -Command "foreach ($f in 'c','cpp','inc','body') { $p = '%XOUT%\' + $f + '.rsp'; (Get-Content $p) -replace '\\','/' | Set-Content -Encoding ascii $p }" || exit /b 1
if "%MODE%"=="web" goto :xweb
rem android is a Linux for the std file path (the app build uses the asset manager file path)
set "XDEF=%XDEF% -DYR_PLATFORM_LINUX"
set "NDK=%LOCALAPPDATA%\Android\Sdk\ndk\27.3.13750724"
set "XBIN=%NDK%\toolchains\llvm\prebuilt\windows-x86_64\bin"
pushd "%XOUT%\obj"
"%XBIN%\clang.exe" --target=aarch64-linux-android28 %XDEF% -c @"%XOUT%\c.rsp" || (popd & exit /b 1)
rem the script side (baked bodies, VM, API tables) without a*b+c contraction, as the engine CMake builds them (spec-51 JR6e)
"%XBIN%\clang++.exe" --target=aarch64-linux-android28 -std=c++17 %XDEF% -ffp-contract=off @"%XOUT%\inc.rsp" -c @"%XOUT%\body.rsp" || (popd & exit /b 1)
popd
(for %%f in ("%XOUT%\obj\*.o") do echo "%%~f") > "%XOUT%\o.rsp"
powershell -NoProfile -Command "(Get-Content '%XOUT%\o.rsp') -replace '\\','/' | Set-Content -Encoding ascii '%XOUT%\o.rsp'" || exit /b 1
"%XBIN%\clang++.exe" --target=aarch64-linux-android28 -std=c++17 %XDEF% -static-libstdc++ @"%XOUT%\inc.rsp" -o "%XOUT%\test_script_perf" @"%XOUT%\cpp.rsp" @"%XOUT%\o.rsp" || exit /b 1
echo ndk build OK: %XOUT%\test_script_perf
exit /b 0

:xweb
set "XDEF=%XDEF% -DYR_PLATFORM_WEB"
if not defined EMSDK ( echo EMSDK is not set & exit /b 1 )
set "EM=%EMSDK%\upstream\emscripten"
set "NODE="
for /d %%d in ("%EMSDK%\node\*") do if exist "%%d\bin\node.exe" set "NODE=%%d\bin\node.exe"
if not defined NODE ( echo node not found under %EMSDK%\node & exit /b 1 )
pushd "%XOUT%\obj"
"%EM%\emcc.exe" %XDEF% -c @"%XOUT%\c.rsp" || (popd & exit /b 1)
"%EM%\em++.exe" -std=c++17 %XDEF% -ffp-contract=off @"%XOUT%\inc.rsp" -c @"%XOUT%\body.rsp" || (popd & exit /b 1)
popd
(for %%f in ("%XOUT%\obj\*.o") do echo "%%~f") > "%XOUT%\o.rsp"
powershell -NoProfile -Command "(Get-Content '%XOUT%\o.rsp') -replace '\\','/' | Set-Content -Encoding ascii '%XOUT%\o.rsp'" || exit /b 1
"%EM%\em++.exe" -std=c++17 %XDEF% -sENVIRONMENT=node -sNODERAWFS=1 -sEXIT_RUNTIME=1 -sALLOW_MEMORY_GROWTH=1 -sSTACK_SIZE=4MB @"%XOUT%\inc.rsp" -o "%XOUT%\test_script_perf.js" @"%XOUT%\cpp.rsp" @"%XOUT%\o.rsp" || exit /b 1
if defined YR_NO_RUN exit /b 0
"%NODE%" "%XOUT%\test_script_perf.js" "%UNITS%\diff"
exit /b %ERRORLEVEL%
