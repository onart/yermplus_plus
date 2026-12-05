@echo off
setlocal enabledelayedexpansion
rem SharedPtr polymorphic layouts (spec-20 R) CPU unit test and micro bench. Calls MSVC directly, separate from the engine targets.
rem   build.bat           check build: /O2, NDEBUG off (alerts log and go on; the test counts them), logs off; then run
rem   build.bat asan      same with /fsanitize=address
rem   build.bat clang     clang-cl from the VS install (check build), then run
rem   build.bat fail      compile_fail.cpp: CASE=0 must compile, CASE=1..6 must each fail to compile
rem   build.bat bench     /O2 /DNDEBUG; runs the micro bench (test_sharedptr.exe bench)
rem   build.bat benchold  like bench with SP_OLD against the headers in SHAREDPTR_SRC (a copy of the pre-R headers): inline layout only
rem   build.bat ndk       Android NDK clang++ aarch64 check build (alerts counted too): build only, run on the device with adb
rem   build.bat mut       like check without running; used by the mutation runner with SHAREDPTR_SRC and MUT_OUT set
rem Set SHAREDPTR_SRC to take yr_shared_ptr.h / .cpp, yr_shared.h, yr_unique.h, yr_log.h from another directory.

set "ROOT=%~dp0..\..\.."
for %%I in ("%ROOT%") do set "ROOT=%%~fI"
set "MODE=%~1"
if "%MODE%"=="" set "MODE=check"
set "OUT=%ROOT%\build\unit\sharedptr\%MODE%"
if "%SHAREDPTR_SRC%"=="" set "SHAREDPTR_SRC=%ROOT%\src\core"
if not "%MUT_OUT%"=="" set "OUT=%MUT_OUT%"
if not exist "%OUT%\" mkdir "%OUT%"
if "%MODE%"=="ndk" goto :ndk

rem vcvars once: skip when the caller already ran it (mutation runner).
if defined VCToolsInstallDir goto :have_vc
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`call "%VSWHERE%" -latest -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul 2>nul || exit /b 1
:have_vc

set "FLAGS=/nologo /std:c++17 /utf-8 /W4 /WX /permissive- /EHs-c- /D_HAS_EXCEPTIONS=0 /DYR_NO_LOG /D_CRT_SECURE_NO_WARNINGS /wd4324 /I"%SHAREDPTR_SRC%""
set "CC=cl"
set "MP=/MP"
if "%MODE%"=="check" set "FLAGS=%FLAGS% /O2 /MT"
if "%MODE%"=="mut" set "FLAGS=%FLAGS% /O2 /MT"
if "%MODE%"=="asan" set "FLAGS=%FLAGS% /O1 /MT /Zi /fsanitize=address"
if "%MODE%"=="bench" set "FLAGS=%FLAGS% /O2 /MT /DNDEBUG"
if "%MODE%"=="benchold" set "FLAGS=%FLAGS% /O2 /MT /DNDEBUG /DSP_OLD"
if "%MODE%"=="clang" (
    set "CC=%VCToolsInstallDir%..\..\Llvm\x64\bin\clang-cl.exe"
    set "FLAGS=%FLAGS% /O2 /MT"
    set "MP="
)
if "%MODE%"=="fail" goto :fail

"%CC%" %FLAGS% %MP% /Fe:"%OUT%\test_sharedptr.exe" /Fo:"%OUT%\\" /Fd:"%OUT%\\" "%~dp0test_sharedptr.cpp" "%SHAREDPTR_SRC%\yr_shared_ptr.cpp" "%ROOT%\src\core\yr_log.cpp" "%ROOT%\src\core\yr_published.cpp" "%ROOT%\src\core\yr_array.cpp" "%ROOT%\src\core\yr_string.cpp" || exit /b 1
if "%MODE%"=="mut" exit /b 0
if "%MODE%"=="bench" (
    "%OUT%\test_sharedptr.exe" bench
    exit /b !ERRORLEVEL!
)
if "%MODE%"=="benchold" (
    "%OUT%\test_sharedptr.exe" bench
    exit /b !ERRORLEVEL!
)
"%OUT%\test_sharedptr.exe"
exit /b %ERRORLEVEL%

:fail
set "BAD=0"
cl %FLAGS% /c /DCASE=0 /Fo:"%OUT%\case0.obj" "%~dp0compile_fail.cpp" >"%OUT%\case0.log" 2>&1
if errorlevel 1 (
    echo FAIL: CASE=0 should compile
    type "%OUT%\case0.log"
    set "BAD=1"
)
for /l %%c in (1,1,6) do (
    cl %FLAGS% /c /DCASE=%%c /Fo:"%OUT%\case%%c.obj" "%~dp0compile_fail.cpp" >"%OUT%\case%%c.log" 2>&1
    if errorlevel 1 (
        findstr /c:"C2338" /c:"static_assert" "%OUT%\case%%c.log" >nul && (echo CASE=%%c fails as expected) || (echo FAIL: CASE=%%c failed without a static_assert & type "%OUT%\case%%c.log" & set "BAD=1")
    ) else (
        echo FAIL: CASE=%%c compiled
        set "BAD=1"
    )
)
exit /b %BAD%

:ndk
set "NDK=%LOCALAPPDATA%\Android\Sdk\ndk\27.3.13750724"
set "NDKCXX=%NDK%\toolchains\llvm\prebuilt\windows-x86_64\bin\clang++.exe"
"%NDKCXX%" --target=aarch64-linux-android28 -std=c++17 -O2 -Wall -Wextra -Werror -static-libstdc++ -DYR_NO_LOG -I"%SHAREDPTR_SRC%" -o "%OUT%\test_sharedptr" "%~dp0test_sharedptr.cpp" "%SHAREDPTR_SRC%\yr_shared_ptr.cpp" "%ROOT%\src\core\yr_log.cpp" "%ROOT%\src\core\yr_published.cpp" "%ROOT%\src\core\yr_array.cpp" "%ROOT%\src\core\yr_string.cpp" || exit /b 1
rem Itanium layout of the compile-fail cases too: CASE=0 must compile, 1..6 must fail.
"%NDKCXX%" --target=aarch64-linux-android28 -std=c++17 -fsyntax-only -DYR_NO_LOG -DCASE=0 -I"%SHAREDPTR_SRC%" "%~dp0compile_fail.cpp" || (echo FAIL: ndk CASE=0 should compile & exit /b 1)
for /l %%c in (1,1,6) do (
    "%NDKCXX%" --target=aarch64-linux-android28 -std=c++17 -fsyntax-only -DYR_NO_LOG -DCASE=%%c -I"%SHAREDPTR_SRC%" "%~dp0compile_fail.cpp" >nul 2>&1 && (echo FAIL: ndk CASE=%%c compiled & exit /b 1)
)
echo ndk build OK: %OUT%\test_sharedptr
exit /b 0
