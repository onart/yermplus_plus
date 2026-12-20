@echo off
setlocal
rem Script compiler (spec-51 JR3) CPU unit test. Calls MSVC directly, separate from the engine targets.
rem   build.bat           NDEBUG build, then run
rem   build.bat asan      same with /fsanitize=address
rem   build.bat mut       like release; used by the mutation runner with COMPILER_SRC set
rem 1) builds the yr_scripting generator and bakes calc\ops.yrs to C++ (the reference)
rem 2) builds the test with the baked C++ and ScriptCompiler + ScriptVm, runs it on the same ops.yrs
rem Engine dependency objs (log, time, containers, math) are built once into build\unit\scriptc\MODE\deps
rem and reused; the generator is rebuilt when missing. The compiler, VM and the test are rebuilt every time.
rem Set COMPILER_SRC to compile yr_script_compiler.cpp from another directory (mutation copies).

set "ROOT=%~dp0..\..\.."
for %%I in ("%ROOT%") do set "ROOT=%%~fI"
set "MODE=%~1"
if "%MODE%"=="" set "MODE=release"
set "OUT=%ROOT%\build\unit\scriptc\%MODE%"
set "SCRIPT_SRC=%ROOT%\src\script"
if "%COMPILER_SRC%"=="" set "COMPILER_SRC=%SCRIPT_SRC%"
set "SCRIPTING_SRC=%ROOT%\tools\yr_scripting"

rem vcvars once: skip when the caller already ran it (mutation runner).
if defined VCToolsInstallDir goto :have_vc
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`call "%VSWHERE%" -latest -property installationPath`) do set "VS=%%i"
rem vcvars itself looks for vswhere on PATH and prints a harmless error when it is not there.
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul 2>nul || exit /b 1
:have_vc

set "FLAGS=/nologo /std:c++17 /utf-8 /W4 /permissive- /EHs-c- /D_HAS_EXCEPTIONS=0 /DNDEBUG /DYR_PLATFORM_WINDOWS /DYR_INTERNAL /D_CRT_SECURE_NO_WARNINGS /I%ROOT%\externals"
if "%MODE%"=="mut" set "MODE_FLAGS=release"
if "%MODE%"=="release" set "MODE_FLAGS=release"
if "%MODE_FLAGS%"=="release" set "FLAGS=%FLAGS% /O2 /MT"
if "%MODE%"=="asan" set "FLAGS=%FLAGS% /O1 /MT /Zi /fsanitize=address"
if not exist "%OUT%\" mkdir "%OUT%"

if not exist "%OUT%\deps\done.txt" (
    if not exist "%OUT%\deps\" mkdir "%OUT%\deps"
    cl %FLAGS% /MP /c /Fo:"%OUT%\deps\\" /Fd:"%OUT%\deps\\" "%ROOT%\src\core\yr_log.cpp" "%ROOT%\src\core\yr_time.cpp" "%ROOT%\src\core\yr_mutex.cpp" "%ROOT%\src\core\yr_published.cpp" "%ROOT%\src\core\yr_string.cpp" "%ROOT%\src\core\yr_array.cpp" "%ROOT%\src\core\yr_json.cpp" "%ROOT%\src\core\yr_map.cpp" "%ROOT%\src\math\yr_math.cpp" || exit /b 1
    echo done> "%OUT%\deps\done.txt"
)

rem 1) generator (front + emit) -> baked ops.yrs.cpp
if not exist "%OUT%\tool\yr_scripting.exe" (
    if not exist "%OUT%\tool\" mkdir "%OUT%\tool"
    rem monocypher: yr_scripting --keygen / bundle signing (spec-51 JR6) -- plain C build, linked below
    cl /nologo /W0 /O2 /MT /c /Fo:"%OUT%\tool\\" "%ROOT%\externals\monocypher\monocypher.c" "%ROOT%\externals\monocypher\monocypher-ed25519.c" || exit /b 1
    cl %FLAGS% /MP /Fe:"%OUT%\tool\yr_scripting.exe" /Fo:"%OUT%\tool\\" /Fd:"%OUT%\tool\\" /I"%SCRIPTING_SRC%" /I"%SCRIPT_SRC%" /I"%ROOT%\src\core" "%SCRIPTING_SRC%\yr_scripting.cpp" "%SCRIPTING_SRC%\yr_scripting_api.cpp" "%SCRIPT_SRC%\yr_script_front.cpp" "%SCRIPT_SRC%\yr_script_check.cpp" "%SCRIPTING_SRC%\yr_scripting_emit.cpp" "%SCRIPTING_SRC%\yr_scripting_lsp.cpp" "%SCRIPTING_SRC%\yr_scripting_project.cpp" "%SCRIPTING_SRC%\yr_scripting_stub.cpp" "%OUT%\deps\yr_log.obj" "%OUT%\deps\yr_published.obj" "%OUT%\deps\yr_string.obj" "%OUT%\deps\yr_array.obj" "%OUT%\deps\yr_json.obj" "%OUT%\deps\yr_map.obj" "%OUT%\tool\monocypher.obj" "%OUT%\tool\monocypher-ed25519.obj" || exit /b 1
)
if exist "%OUT%\gen\" rmdir /s /q "%OUT%\gen"
"%OUT%\tool\yr_scripting.exe" --project "%~dp0project.yrproject" --unit calc --out "%OUT%\gen" --stamp "%OUT%\gen\yrs.stamp" || exit /b 1

rem 2) test: baked C++ + compiler + VM
if not exist "%OUT%\test\" mkdir "%OUT%\test"
cl %FLAGS% /MP /Fe:"%OUT%\test\test_script_compiler.exe" /Fo:"%OUT%\test\\" /Fd:"%OUT%\test\\" /I"%ROOT%\src" /I"%ROOT%\src\core" /I"%SCRIPT_SRC%" /I"%OUT%\gen" "%~dp0test_script_compiler.cpp" "%OUT%\gen\ops.yrs.cpp" "%COMPILER_SRC%\yr_script_compiler.cpp" "%SCRIPT_SRC%\yr_script_front.cpp" "%SCRIPT_SRC%\yr_script_check.cpp" "%SCRIPT_SRC%\yr_script_vm.cpp" "%SCRIPT_SRC%\yr_script_vm_run.cpp" "%SCRIPT_SRC%\yr_script_api.cpp" "%OUT%\deps\*.obj" || exit /b 1
"%OUT%\test\test_script_compiler.exe" "%~dp0calc\ops.yrs"
exit /b %ERRORLEVEL%
