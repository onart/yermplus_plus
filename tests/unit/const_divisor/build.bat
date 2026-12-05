@echo off
setlocal
rem ConstDivisor (spec-15 B) CPU unit test and measurement. Calls MSVC directly, separate from the engine targets.
rem   build.bat           check build: /O2, NDEBUG off (alerts log and go on; the test counts them), logs off; then run (SSE2 4-lane)
rem   build.bat scalar    same, with the intrinsic-free 4-lane version (yr_simd_ops_scalar.h)
rem   build.bat asan      same as check with /fsanitize=address
rem   build.bat full      /O2 /DNDEBUG; the 2^32 exhaustive sweep (test_const_divisor.exe full), threads in parallel
rem   build.bat bench     /O2 /DNDEBUG; the measurement (test_const_divisor.exe bench)
rem   build.bat mut       like check without running; used by the mutation runner with CD_SRC set
rem   build.bat ndk       Android NDK clang++ aarch64 (NEON 4-lane): build the executable only, no device run
rem Set CD_SRC to take src\math from another directory (mutation copies; it needs a sibling core\ with the headers).

set "ROOT=%~dp0..\..\.."
for %%I in ("%ROOT%") do set "ROOT=%%~fI"
set "MODE=%~1"
if "%MODE%"=="" set "MODE=check"
set "OUT=%ROOT%\build\unit\const_divisor\%MODE%"
if "%CD_SRC%"=="" set "CD_SRC=%ROOT%\src\math"
if not exist "%OUT%\" mkdir "%OUT%"

if "%MODE%"=="ndk" goto :ndk

rem vcvars once: skip when the caller already ran it (mutation runner).
if defined VCToolsInstallDir goto :have_vc
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`call "%VSWHERE%" -latest -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul 2>nul || exit /b 1
:have_vc

set "FLAGS=/nologo /std:c++17 /utf-8 /W4 /permissive- /EHs-c- /D_HAS_EXCEPTIONS=0 /DYR_PLATFORM_WINDOWS /D_CRT_SECURE_NO_WARNINGS /I"%CD_SRC%""
set "SRCS="%~dp0test_const_divisor.cpp" "%CD_SRC%\yr_const_divisor.cpp" "%CD_SRC%\yr_math.cpp" "%ROOT%\src\core\yr_log.cpp" "%ROOT%\src\core\yr_published.cpp" "%ROOT%\src\core\yr_array.cpp" "%ROOT%\src\core\yr_string.cpp""
if "%MODE%"=="check" set "FLAGS=%FLAGS% /O2 /MT /DYR_NO_LOG"
if "%MODE%"=="mut" set "FLAGS=%FLAGS% /O2 /MT /DYR_NO_LOG"
if "%MODE%"=="scalar" (
    set "FLAGS=%FLAGS% /O2 /MT /DYR_NO_LOG /DYR_SIMD_SCALAR_TEST"
    set "SRCS="%~dp0test_const_divisor.cpp" "%CD_SRC%\yr_const_divisor.cpp" "%ROOT%\src\core\yr_log.cpp" "%ROOT%\src\core\yr_published.cpp" "%ROOT%\src\core\yr_array.cpp" "%ROOT%\src\core\yr_string.cpp""
)
if "%MODE%"=="asan" set "FLAGS=%FLAGS% /O1 /MT /Zi /fsanitize=address /DYR_NO_LOG"
if "%MODE%"=="full" set "FLAGS=%FLAGS% /O2 /MT /DNDEBUG /DYR_NO_LOG"
if "%MODE%"=="bench" set "FLAGS=%FLAGS% /O2 /MT /DNDEBUG /DYR_NO_LOG"

cl %FLAGS% /MP /Fe:"%OUT%\test_const_divisor.exe" /Fo:"%OUT%\\" /Fd:"%OUT%\\" %SRCS% || exit /b 1
if "%MODE%"=="mut" exit /b 0
if "%MODE%"=="full" ( "%OUT%\test_const_divisor.exe" full & exit /b %ERRORLEVEL% )
if "%MODE%"=="bench" ( "%OUT%\test_const_divisor.exe" bench & exit /b %ERRORLEVEL% )
"%OUT%\test_const_divisor.exe"
exit /b %ERRORLEVEL%

:ndk
set "NDK=%LOCALAPPDATA%\Android\Sdk\ndk\27.3.13750724"
"%NDK%\toolchains\llvm\prebuilt\windows-x86_64\bin\clang++.exe" --target=aarch64-linux-android28 -std=c++17 -O2 -Wall -Wextra -static-libstdc++ -DNDEBUG -DYR_NO_LOG -I"%CD_SRC%" -o "%OUT%\test_const_divisor" "%~dp0test_const_divisor.cpp" "%CD_SRC%\yr_const_divisor.cpp" "%CD_SRC%\yr_math.cpp" "%ROOT%\src\core\yr_log.cpp" "%ROOT%\src\core\yr_published.cpp" "%ROOT%\src\core\yr_array.cpp" "%ROOT%\src\core\yr_string.cpp" || exit /b 1
echo ndk build OK: %OUT%\test_const_divisor
exit /b 0
