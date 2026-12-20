@echo off
setlocal
rem Script VM core (spec-51 JR2) CPU unit test. Calls MSVC directly, separate from the engine targets.
rem   build.bat           NDEBUG build, then run
rem   build.bat asan      same with /fsanitize=address
rem   build.bat mut       like release; used by the mutation runner with VM_SRC set
rem   build.bat debug     /MTd /D_DEBUG (debug iterators); NDEBUG stays so alerts do not break
rem   build.bat clang     clang-cl from the VS install, /O2 /MT (computed goto dispatch, spec-57 JO4)
rem Engine dependency objs (log, time, containers, math) are built once into build\unit\scriptvm\MODE\deps
rem and reused. yr_script_vm.cpp and the test are rebuilt every time.
rem Set VM_SRC to compile yr_script_vm.cpp from another directory (mutation copies).

set "ROOT=%~dp0..\..\.."
for %%I in ("%ROOT%") do set "ROOT=%%~fI"
set "MODE=%~1"
if "%MODE%"=="" set "MODE=release"
set "OUT=%ROOT%\build\unit\scriptvm\%MODE%"
if "%VM_SRC%"=="" set "VM_SRC=%ROOT%\src\script"

rem vcvars once: skip when the caller already ran it (mutation runner).
if defined VCToolsInstallDir goto :have_vc
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`call "%VSWHERE%" -latest -property installationPath`) do set "VS=%%i"
rem vcvars itself looks for vswhere on PATH and prints a harmless error when it is not there.
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul 2>nul || exit /b 1
:have_vc

set "FLAGS=/nologo /std:c++17 /utf-8 /W4 /permissive- /EHs-c- /D_HAS_EXCEPTIONS=0 /DNDEBUG /DYR_PLATFORM_WINDOWS /DYR_INTERNAL /D_CRT_SECURE_NO_WARNINGS /I%ROOT%\externals"
set "CC=cl"
if "%MODE%"=="clang" set "CC=%VCINSTALLDIR%Tools\Llvm\x64\bin\clang-cl.exe"
if "%MODE%"=="clang" set "MODE_FLAGS=release"
if "%MODE%"=="mut" set "MODE_FLAGS=release"
if "%MODE%"=="release" set "MODE_FLAGS=release"
if "%MODE_FLAGS%"=="release" set "FLAGS=%FLAGS% /O2 /MT"
if "%MODE%"=="asan" set "FLAGS=%FLAGS% /O1 /MT /Zi /fsanitize=address"
if "%MODE%"=="debug" set "FLAGS=%FLAGS% /Od /MTd /D_DEBUG /D_ITERATOR_DEBUG_LEVEL=2"

if not exist "%OUT%\deps\done.txt" (
    if not exist "%OUT%\deps\" mkdir "%OUT%\deps"
    "%CC%" %FLAGS% /MP /c /Fo:"%OUT%\deps\\" /Fd:"%OUT%\deps\\" "%ROOT%\src\core\yr_log.cpp" "%ROOT%\src\core\yr_time.cpp" "%ROOT%\src\core\yr_mutex.cpp" "%ROOT%\src\core\yr_published.cpp" "%ROOT%\src\core\yr_string.cpp" "%ROOT%\src\core\yr_array.cpp" "%ROOT%\src\math\yr_math.cpp" || exit /b 1
    echo done> "%OUT%\deps\done.txt"
)

if not exist "%OUT%\test\" mkdir "%OUT%\test"
"%CC%" %FLAGS% /MP /Fe:"%OUT%\test\test_script_vm.exe" /Fo:"%OUT%\test\\" /Fd:"%OUT%\test\\" /I"%ROOT%\src\core" "%~dp0test_script_vm.cpp" "%VM_SRC%\yr_script_vm.cpp" "%VM_SRC%\yr_script_vm_run.cpp" "%ROOT%\src\script\yr_script_api.cpp" "%OUT%\deps\*.obj" || exit /b 1
"%OUT%\test\test_script_vm.exe"
exit /b %ERRORLEVEL%
