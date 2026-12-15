@echo off
setlocal
rem Baked-script performance test (spec-37 JIe, unit/scripting_perf — perf). Calls MSVC directly, Release (/O2) only.
rem   build.bat   the generator from tools\yr_scripting, the math module stub (clang-cl: YR_SCRIPTING_CLANG, else the Visual Studio LLVM
rem               component), units\perf -> C++, then test_scripting_perf (ScriptWave vs the hand-written CppWave) built with the ECS sources and run.

set "ROOT=%~dp0..\..\.."
for %%I in ("%ROOT%") do set "ROOT=%%~fI"
set "OUT=%ROOT%\build\unit\scripting_perf"
set "SRC=%ROOT%\tools\yr_scripting"

if defined VCToolsInstallDir goto :have_vc
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`call "%VSWHERE%" -latest -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul 2>nul || exit /b 1
:have_vc

set "FLAGS=/nologo /std:c++17 /utf-8 /W4 /permissive- /EHs-c- /D_HAS_EXCEPTIONS=0 /DNDEBUG /DYR_PLATFORM_WINDOWS /DYR_INTERNAL /D_CRT_SECURE_NO_WARNINGS /wd4324 /O2 /MT /I%ROOT%\externals"

if not exist "%OUT%\deps_tool\done.txt" (
    if not exist "%OUT%\deps_tool\" mkdir "%OUT%\deps_tool"
    cl %FLAGS% /MP /c /Fo:"%OUT%\deps_tool\\" /Fd:"%OUT%\deps_tool\\" "%ROOT%\src\core\yr_array.cpp" "%ROOT%\src\core\yr_json.cpp" "%ROOT%\src\core\yr_log.cpp" "%ROOT%\src\core\yr_map.cpp" "%ROOT%\src\core\yr_published.cpp" "%ROOT%\src\core\yr_string.cpp" || exit /b 1
    echo done> "%OUT%\deps_tool\done.txt"
)
if not exist "%OUT%\deps\done.txt" (
    if not exist "%OUT%\deps\" mkdir "%OUT%\deps"
    cl %FLAGS% /MP /c /Fo:"%OUT%\deps\\" /Fd:"%OUT%\deps\\" "%ROOT%\src\core\yr_generic_update.cpp" "%ROOT%\src\core\yr_update.cpp" "%ROOT%\src\core\yr_frame_stats.cpp" "%ROOT%\src\core\yr_thread_pool.cpp" "%ROOT%\src\core\yr_shared_ptr.cpp" "%ROOT%\src\core\yr_system.cpp" "%ROOT%\src\core\yr_log.cpp" "%ROOT%\src\core\yr_published.cpp" "%ROOT%\src\core\yr_map.cpp" "%ROOT%\src\core\yr_hash_map.cpp" "%ROOT%\src\core\yr_deque.cpp" "%ROOT%\src\core\yr_time.cpp" "%ROOT%\src\core\yr_mutex.cpp" "%ROOT%\src\core\yr_array.cpp" "%ROOT%\src\core\yr_string.cpp" || exit /b 1
    echo done> "%OUT%\deps\done.txt"
)

rem 1) generator
if not exist "%OUT%\tool\" mkdir "%OUT%\tool"
cl %FLAGS% /MP /Fe:"%OUT%\tool\yr_scripting.exe" /Fo:"%OUT%\tool\\" /Fd:"%OUT%\tool\\" /I"%SRC%" /I"%ROOT%\src\script" /I"%ROOT%\src\core" "%SRC%\yr_scripting.cpp" "%SRC%\yr_scripting_api.cpp" "%ROOT%\src\script\yr_script_front.cpp" "%ROOT%\src\script\yr_script_check.cpp" "%SRC%\yr_scripting_emit.cpp" "%SRC%\yr_scripting_lsp.cpp" "%SRC%\yr_scripting_project.cpp" "%SRC%\yr_scripting_stub.cpp" "%OUT%\deps_tool\*.obj" || exit /b 1

rem 2) math stub (clang-cl) and the unit perf
set "CLANG=%YR_SCRIPTING_CLANG%"
if "%CLANG%"=="" set "CLANG=%VCINSTALLDIR%Tools\Llvm\x64\bin\clang-cl.exe"
if not exist "%CLANG%" (
    echo [scripting_perf] no clang-cl: %CLANG%
    exit /b 1
)
set "TOOL=%OUT%\tool\yr_scripting.exe"
set "UOUT=%OUT%\units"
if exist "%UOUT%\" rmdir /s /q "%UOUT%"
"%TOOL%" --stub --clang "%CLANG%" --name math --out "%UOUT%\stubs\math.yrstub" --spell-root "%ROOT%\src" -I "%ROOT%\src" -I "%ROOT%\src\core" -D YR_PLATFORM_WINDOWS --headers "%ROOT%\src\math\yr_math.h" || exit /b 1
"%TOOL%" --project "%~dp0units\project.yrproject" --unit perf --out "%UOUT%\perf" --stamp "%UOUT%\perf\yrs.stamp" --stub "%UOUT%\stubs\math.yrstub" || exit /b 1

rem 3) the test: generated body + hand-written part, ECS sources
if not exist "%OUT%\bin\" mkdir "%OUT%\bin"
cl %FLAGS% /MP /Fe:"%OUT%\bin\test_scripting_perf.exe" /Fo:"%OUT%\bin\\" /Fd:"%OUT%\bin\\" /I"%ROOT%\src" /I"%ROOT%\src\core" /I"%UOUT%\perf" "%~dp0test_scripting_perf.cpp" "%UOUT%\perf\wave.yrs.cpp" "%OUT%\deps\*.obj" || exit /b 1
"%OUT%\bin\test_scripting_perf.exe" || exit /b 1
echo [scripting_perf] OK
exit /b 0
