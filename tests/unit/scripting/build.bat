@echo off
setlocal
rem Baked-script generator (spec-37 JIa, tools/yr_scripting) unit test. Calls MSVC directly, separate from the engine targets.
rem   build.bat           NDEBUG build: the generator from SCRIPTING_SRC, the in-process front test (test_scripting_front),
rem                       then the generator turns yrs\ into C++ and test_scripting builds it with the stage/ECS sources and runs
rem   build.bat asan      same with /fsanitize=address
rem   build.bat mut       like release; the mutation runner sets SCRIPTING_SRC to a mutated copy of tools\yr_scripting
rem                       and FRONT_SRC to a mutated copy of src\script (the front end the engine shares, spec-51 JR3)
rem Build units (JIb): stubs with the real clang-cl (YR_SCRIPTING_CLANG, else the Visual Studio LLVM component), the generator per unit
rem (units\project.yrproject: core, play), test_scripting_units, and the boundary check (a stale play header must not compile against
rem a core regenerated from units\variant), then the engine API drift check (src\script\gen against a fresh --api run, spec-51 JR4).
rem Engine dependency objs are built once into build\unit\scripting\MODE\deps (ECS, assets, log) and deps_tool (generator core);
rem the stage sources are rebuilt every time (like unit\stage).

set "ROOT=%~dp0..\..\.."
for %%I in ("%ROOT%") do set "ROOT=%%~fI"
set "MODE=%~1"
if "%MODE%"=="" set "MODE=release"
set "OUT=%ROOT%\build\unit\scripting\%MODE%"
if "%SCRIPTING_SRC%"=="" set "SCRIPTING_SRC=%ROOT%\tools\yr_scripting"
if "%FRONT_SRC%"=="" set "FRONT_SRC=%ROOT%\src\script"

if defined VCToolsInstallDir goto :have_vc
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`call "%VSWHERE%" -latest -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul 2>nul || exit /b 1
:have_vc

set "FLAGS=/nologo /std:c++17 /utf-8 /W4 /permissive- /EHs-c- /D_HAS_EXCEPTIONS=0 /DNDEBUG /DYR_PLATFORM_WINDOWS /DYR_INTERNAL /D_CRT_SECURE_NO_WARNINGS /wd4324 /I%ROOT%\externals"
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

if not exist "%OUT%\deps_tool\done.txt" (
    if not exist "%OUT%\deps_tool\" mkdir "%OUT%\deps_tool"
    cl %FLAGS% /MP /c /Fo:"%OUT%\deps_tool\\" /Fd:"%OUT%\deps_tool\\" "%ROOT%\src\core\yr_array.cpp" "%ROOT%\src\core\yr_json.cpp" "%ROOT%\src\core\yr_log.cpp" "%ROOT%\src\core\yr_map.cpp" "%ROOT%\src\core\yr_published.cpp" "%ROOT%\src\core\yr_string.cpp" || exit /b 1
    echo done> "%OUT%\deps_tool\done.txt"
)
rem --keygen (spec-51 JR5d): Ed25519 from Monocypher, C objects next to the tool's deps
if not exist "%OUT%\deps_tool\monocypher-ed25519.obj" (
    if not exist "%OUT%\deps_tool\" mkdir "%OUT%\deps_tool"
    cl %CFLAGS% /c /Fo:"%OUT%\deps_tool\\" /Fd:"%OUT%\deps_tool\\" "%ROOT%\externals\monocypher\monocypher.c" "%ROOT%\externals\monocypher\monocypher-ed25519.c" || exit /b 1
)
if not exist "%OUT%\deps\done.txt" (
    if not exist "%OUT%\deps\" mkdir "%OUT%\deps"
    cl %CFLAGS% /MP /c /Fo:"%OUT%\deps\\" /Fd:"%OUT%\deps\\" "%ROOT%\externals\zstd\common\*.c" "%ROOT%\externals\zstd\decompress\*.c" "%ROOT%\externals\lz4\lz4.c" || exit /b 1
    cl %FLAGS% /MP /c /Fo:"%OUT%\deps\\" /Fd:"%OUT%\deps\\" "%ROOT%\src\core\yr_generic_update.cpp" "%ROOT%\src\core\yr_update.cpp" "%ROOT%\src\core\yr_frame_stats.cpp" "%ROOT%\src\core\yr_asset_manager.cpp" "%ROOT%\src\core\yr_device_lost.cpp" "%ROOT%\src\core\yr_thread_pool.cpp" "%ROOT%\src\core\yr_shared_ptr.cpp" "%ROOT%\src\core\yr_system.cpp" "%ROOT%\src\platform\yr_file.cpp" "%ROOT%\src\platform\yr_file_std.cpp" "%ROOT%\src\core\yr_log.cpp" "%ROOT%\src\core\yr_published.cpp" "%ROOT%\src\core\yr_map.cpp" "%ROOT%\src\core\yr_hash_map.cpp" "%ROOT%\src\core\yr_deque.cpp" "%ROOT%\src\core\yr_time.cpp" "%ROOT%\src\core\yr_mutex.cpp" || exit /b 1
    echo done> "%OUT%\deps\done.txt"
)

rem 1) generator and the in-process front test (SCRIPTING_SRC + FRONT_SRC)
if not exist "%OUT%\tool\" mkdir "%OUT%\tool"
cl %FLAGS% /MP /Fe:"%OUT%\tool\yr_scripting.exe" /Fo:"%OUT%\tool\\" /Fd:"%OUT%\tool\\" /I"%SCRIPTING_SRC%" /I"%FRONT_SRC%" /I"%ROOT%\src\core" "%SCRIPTING_SRC%\yr_scripting.cpp" "%SCRIPTING_SRC%\yr_scripting_api.cpp" "%FRONT_SRC%\yr_script_front.cpp" "%FRONT_SRC%\yr_script_check.cpp" "%SCRIPTING_SRC%\yr_scripting_emit.cpp" "%SCRIPTING_SRC%\yr_scripting_lsp.cpp" "%SCRIPTING_SRC%\yr_scripting_project.cpp" "%SCRIPTING_SRC%\yr_scripting_stub.cpp" "%OUT%\deps_tool\*.obj" || exit /b 1
if not exist "%OUT%\front\" mkdir "%OUT%\front"
cl %FLAGS% /MP /Fe:"%OUT%\front\test_scripting_front.exe" /Fo:"%OUT%\front\\" /Fd:"%OUT%\front\\" /I"%SCRIPTING_SRC%" /I"%FRONT_SRC%" /I"%ROOT%\src\core" "%~dp0test_scripting_front.cpp" "%FRONT_SRC%\yr_script_front.cpp" "%FRONT_SRC%\yr_script_check.cpp" "%SCRIPTING_SRC%\yr_scripting_emit.cpp" "%OUT%\deps_tool\*.obj" || exit /b 1
set "FAILED=0"
"%OUT%\front\test_scripting_front.exe" || set "FAILED=1"
if "%FAILED%"=="1" if defined YR_STOP_FIRST exit /b 1

rem 2) generate tests\unit\scripting\yrs into OUT\yrs, build the generated code with the stage sources and run
if exist "%OUT%\yrs\" rmdir /s /q "%OUT%\yrs"
"%OUT%\tool\yr_scripting.exe" --root "%~dp0yrs" --out "%OUT%\yrs" --stamp "%OUT%\yrs\yrs.stamp" --depfile "%OUT%\yrs\yrs.d" --project "%~dp0yrs\project.yrproject" parts/shapes.yrs parts/probe.yrs || exit /b 1
if not exist "%OUT%\gen\" mkdir "%OUT%\gen"
cl %FLAGS% /MP /Fe:"%OUT%\gen\test_scripting.exe" /Fo:"%OUT%\gen\\" /Fd:"%OUT%\gen\\" /I"%ROOT%\src" /I"%ROOT%\src\core" /I"%OUT%\yrs" "%~dp0test_scripting.cpp" "%OUT%\yrs\game.yrs.reg.cpp" "%ROOT%\src\core\yr_stage_record.cpp" "%ROOT%\src\core\yr_stage.cpp" "%ROOT%\src\core\yr_json.cpp" "%ROOT%\src\core\yr_array.cpp" "%ROOT%\src\core\yr_string.cpp" "%OUT%\deps\*.obj" || exit /b 1
"%OUT%\gen\test_scripting.exe" "%OUT%\tool\yr_scripting.exe" "%~dp0yrs" "%~dp0yrs\project.yrproject" "%OUT%\yrs" || set "FAILED=1"
if "%FAILED%"=="1" if defined YR_STOP_FIRST exit /b 1

rem 3) build units: stubs (clang-cl) -> generator per unit -> test_scripting_units
set "CLANG=%YR_SCRIPTING_CLANG%"
if "%CLANG%"=="" set "CLANG=%VCINSTALLDIR%Tools\Llvm\x64\bin\clang-cl.exe"
if not exist "%CLANG%" (
    echo [scripting] no clang-cl: %CLANG%
    exit /b 1
)
set "TOOL=%OUT%\tool\yr_scripting.exe"
set "UNITS=%~dp0units"
set "UOUT=%OUT%\units"
if exist "%UOUT%\" rmdir /s /q "%UOUT%"
rem include_first.h goes first and reaches note.h as "../core/note.h": clang then names note.h with '..', and the stub's declaration file (JId go-to-definition) must still come out without it
"%TOOL%" --stub --clang "%CLANG%" --name core --out "%UOUT%\stubs\core.yrstub" -I "%ROOT%\src" -I "%ROOT%\src\core" -D YR_PLATFORM_WINDOWS --headers "%UNITS%\core\include_first.h" "%UNITS%\core\note.h" || exit /b 1
"%TOOL%" --stub --clang "%CLANG%" --name asset --out "%UOUT%\stubs\asset.yrstub" --spell-root "%ROOT%\src" -I "%ROOT%\src" -I "%ROOT%\src\core" -D YR_PLATFORM_WINDOWS --headers "%ROOT%\src\core\yr_asset_manager.h" || exit /b 1
"%TOOL%" --stub --clang "%CLANG%" --name math --out "%UOUT%\stubs\math.yrstub" --spell-root "%ROOT%\src" -I "%ROOT%\src" -I "%ROOT%\src\core" -D YR_PLATFORM_WINDOWS --headers "%ROOT%\src\math\yr_math.h" || exit /b 1
for %%U in (core play) do (
    "%TOOL%" --project "%UNITS%\project.yrproject" --unit %%U --out "%UOUT%\%%U" --stamp "%UOUT%\%%U\yrs.stamp" --stub "%UOUT%\stubs\core.yrstub" --stub "%UOUT%\stubs\asset.yrstub" --stub "%UOUT%\stubs\math.yrstub" || exit /b 1
)
rem 3b) interpreted unit (spec-51 JR5c): mods (mode interpreted) is not read while baking core/play above (its source is broken on purpose),
rem asking to bake it fails, and a hard unit may not ref it
"%TOOL%" --project "%UNITS%\project.yrproject" --unit mods --out "%UOUT%\mods" --stamp "%UOUT%\mods\yrs.stamp" > "%UOUT%\mods.log" 2>&1
if not errorlevel 1 (
    echo FAIL interpreted: baking the interpreted unit succeeded
    set "FAILED=1"
)
findstr /c:"mode interpreted" "%UOUT%\mods.log" >nul || (
    echo FAIL interpreted: no interpreted-unit message
    set "FAILED=1"
)
"%TOOL%" --project "%UNITS%\project_interp_ref.yrproject" --unit core --out "%UOUT%\interp_ref" --stamp "%UOUT%\interp_ref\yrs.stamp" > "%UOUT%\interp_ref.log" 2>&1
if not errorlevel 1 (
    echo FAIL interpreted: a hard unit referring to an interpreted unit was baked
    set "FAILED=1"
)
findstr /c:"core.refs mods" "%UOUT%\interp_ref.log" >nul || (
    echo FAIL interpreted: no refs message
    set "FAILED=1"
)
if "%FAILED%"=="0" echo OK: interpreted unit is not baked
rem 3c) signing keys (spec-51 JR5d): --keygen writes a 32-byte seed and a 32-byte public key and prints 64 hex digits, never overwrites
set "KEYS=%OUT%\keys"
if exist "%KEYS%\" rmdir /s /q "%KEYS%"
mkdir "%KEYS%"
"%TOOL%" --keygen "%KEYS%\seed.bin" "%KEYS%\public.bin" > "%KEYS%\keygen.out" 2> "%KEYS%\keygen.err"
if errorlevel 1 (
    echo FAIL keygen: failed
    set "FAILED=1"
)
for %%F in ("%KEYS%\seed.bin" "%KEYS%\public.bin") do if not "%%~zF"=="32" (
    echo FAIL keygen: %%~nxF is not 32 bytes
    set "FAILED=1"
)
for %%F in ("%KEYS%\keygen.out") do if not "%%~zF"=="66" (
    echo FAIL keygen: stdout is not 64 hex digits and a line end
    set "FAILED=1"
)
copy /y "%KEYS%\seed.bin" "%KEYS%\seed.keep" >nul
"%TOOL%" --keygen "%KEYS%\seed.bin" "%KEYS%\other.bin" > nul 2> "%KEYS%\again.err"
if not errorlevel 1 (
    echo FAIL keygen: an existing seed file was overwritten
    set "FAILED=1"
)
fc /b "%KEYS%\seed.bin" "%KEYS%\seed.keep" >nul || (
    echo FAIL keygen: the seed changed
    set "FAILED=1"
)
"%TOOL%" --keygen "%KEYS%\seed2.bin" "%KEYS%\public2.bin" > nul 2>&1
fc /b "%KEYS%\seed.bin" "%KEYS%\seed2.bin" >nul && (
    echo FAIL keygen: two seeds are the same
    set "FAILED=1"
)
if "%FAILED%"=="0" echo OK: keygen
if not exist "%OUT%\units_bin\" mkdir "%OUT%\units_bin"
cl %FLAGS% /MP /Fe:"%OUT%\units_bin\test_scripting_units.exe" /Fo:"%OUT%\units_bin\\" /Fd:"%OUT%\units_bin\\" /I"%ROOT%\src" /I"%ROOT%\src\core" /I"%SCRIPTING_SRC%" /I"%FRONT_SRC%" /I"%UOUT%\core" /I"%UOUT%\play" "%~dp0test_scripting_units.cpp" "%UOUT%\core\core.yrs.reg.cpp" "%UOUT%\play\play.yrs.reg.cpp" "%UOUT%\core\shapes.yrs.cpp" "%UOUT%\play\player.yrs.cpp" "%UOUT%\play\mover.yrs.cpp" "%SCRIPTING_SRC%\yr_scripting_stub.cpp" "%ROOT%\src\core\yr_stage_record.cpp" "%ROOT%\src\core\yr_stage.cpp" "%ROOT%\src\core\yr_json.cpp" "%ROOT%\src\core\yr_array.cpp" "%ROOT%\src\core\yr_string.cpp" "%OUT%\deps\*.obj" || exit /b 1
rem line table (JIc): the body compiled with /Z7 (CodeView in the obj), read by llvm-readobj next to clang-cl
for %%D in ("%CLANG%") do set "LLVM_BIN=%%~dpD"
if not exist "%UOUT%\lines\" mkdir "%UOUT%\lines"
cl %FLAGS% /Z7 /Od /c /Fo:"%UOUT%\lines\mover.obj" /I"%ROOT%\src" /I"%ROOT%\src\core" /I"%UOUT%\core" /I"%UOUT%\play" "%UOUT%\play\mover.yrs.cpp" >nul || exit /b 1
"%LLVM_BIN%llvm-readobj.exe" --codeview "%UOUT%\lines\mover.obj" > "%UOUT%\lines\mover.cv.txt" || exit /b 1
"%OUT%\units_bin\test_scripting_units.exe" "%UOUT%\stubs" "%UOUT%\lines\mover.cv.txt" || set "FAILED=1"
if "%FAILED%"=="1" if defined YR_STOP_FIRST exit /b 1

rem 4) boundary: core regenerated from units\variant (Pad changed), play's header left as it was -> the layout static_assert stops the compile
"%TOOL%" --project "%UNITS%\project_variant.yrproject" --unit core --out "%UOUT%\variant\core" --stamp "%UOUT%\variant\core\yrs.stamp" --stub "%UOUT%\stubs\core.yrstub" --stub "%UOUT%\stubs\asset.yrstub" --stub "%UOUT%\stubs\math.yrstub" || exit /b 1
> "%UOUT%\variant\stale.cpp" echo #include "play.yrs.h"
cl %FLAGS% /Zs /I"%ROOT%\src" /I"%ROOT%\src\core" /I"%UOUT%\variant\core" /I"%UOUT%\play" "%UOUT%\variant\stale.cpp" > "%UOUT%\variant\stale.log" 2>&1
if not errorlevel 1 (
    echo FAIL boundary: a stale play header compiled against the changed core
    set "FAILED=1"
)
findstr /c:"C2338" "%UOUT%\variant\stale.log" | findstr /c:"Pad" >nul || (
    echo FAIL boundary: the compile error is not the layout static_assert
    set "FAILED=1"
)
if "%FAILED%"=="0" echo OK: boundary static_assert stops the stale header

rem 5) drift (spec-51 JR4): the engine API tables committed in src\script\gen must equal a fresh --api run over the current headers
set "AOUT=%OUT%\api"
if exist "%AOUT%\" rmdir /s /q "%AOUT%"
"%TOOL%" --api --clang "%CLANG%" --src "%ROOT%\src" --out "%AOUT%\gen" --work "%AOUT%\work" > "%OUT%\api.log" 2>&1 || (
    echo FAIL api: yr_scripting --api failed, see %OUT%\api.log
    exit /b 1
)
set "DRIFT=0"
for %%F in ("%ROOT%\src\script\gen\*.cpp") do (
    fc /b "%%F" "%AOUT%\gen\%%~nxF" >nul 2>nul || (
        echo FAIL api drift: %%~nxF differs from a fresh --api run - regenerate src\script\gen
        set "DRIFT=1"
    )
)
for %%F in ("%AOUT%\gen\*.cpp") do (
    if not exist "%ROOT%\src\script\gen\%%~nxF" (
        echo FAIL api drift: %%~nxF is new - regenerate src\script\gen
        set "DRIFT=1"
    )
)
if "%DRIFT%"=="1" set "FAILED=1"
if "%DRIFT%"=="0" echo OK: src\script\gen matches a fresh --api run
exit /b %FAILED%
