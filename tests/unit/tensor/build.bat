@echo off
setlocal
rem Tensor (spec-13 A1, A2) CPU unit test and baseline measurement. Calls MSVC directly, separate from the engine targets.
rem   build.bat           check build: /O2, NDEBUG off (alerts log and go on; the test counts them), logs off; then run
rem   build.bat asan      same with /fsanitize=address
rem   build.bat bench     /O2 /DNDEBUG; runs the bandwidth measurement (test_tensor.exe bench)
rem   build.bat mmbench   /O2 /DNDEBUG; runs the matmul measurement (test_tensor.exe mmbench)
rem   build.bat mut       like check without running; used by the mutation runner with TENSOR_SRC set
rem   build.bat ndk       Android NDK clang++ aarch64 (scalar + NEON stages, NDEBUG off, alerts counted too): build only, run on the
rem                       device with adb (test_tensor [forcepar|bench|mmbench|parbench])
rem yr_tensor_avx2.cpp and yr_tensor_matmul_avx2.cpp get /arch:AVX2 like yr_apply_simd_flags does in the engine build.
rem Set TENSOR_SRC to compile the tensor sources from another directory (mutation copies).

set "ROOT=%~dp0..\..\.."
for %%I in ("%ROOT%") do set "ROOT=%%~fI"
set "MODE=%~1"
if "%MODE%"=="" set "MODE=check"
set "OUT=%ROOT%\build\unit\tensor\%MODE%"
if "%TENSOR_SRC%"=="" set "TENSOR_SRC=%ROOT%\src\math"
if "%MODE%"=="ndk" goto :ndk

rem vcvars once: skip when the caller already ran it (mutation runner).
if defined VCToolsInstallDir goto :have_vc
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`call "%VSWHERE%" -latest -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul 2>nul || exit /b 1
:have_vc

set "FLAGS=/nologo /std:c++17 /utf-8 /W4 /permissive- /EHs-c- /D_HAS_EXCEPTIONS=0 /DYR_PLATFORM_WINDOWS /DYR_INTERNAL /D_CRT_SECURE_NO_WARNINGS /I%ROOT%\src\math"
if "%MODE%"=="check" set "FLAGS=%FLAGS% /O2 /MT /DYR_NO_LOG"
if "%MODE%"=="mut" set "FLAGS=%FLAGS% /O2 /MT /DYR_NO_LOG"
if "%MODE%"=="asan" set "FLAGS=%FLAGS% /O1 /MT /Zi /fsanitize=address /DYR_NO_LOG"
if "%MODE%"=="bench" set "FLAGS=%FLAGS% /O2 /MT /DNDEBUG"
if "%MODE%"=="mmbench" set "FLAGS=%FLAGS% /O2 /MT /DNDEBUG"
if "%MODE%"=="parbench" set "FLAGS=%FLAGS% /O2 /MT /DNDEBUG"

if not exist "%OUT%\avx2\" mkdir "%OUT%\avx2"
rem The AVX2 stage files alone get /arch:AVX2; everything else stays at the x86-64 baseline.
cl %FLAGS% /arch:AVX2 /MP /c /Fo:"%OUT%\avx2\\" /Fd:"%OUT%\avx2\\" "%TENSOR_SRC%\yr_tensor_avx2.cpp" "%TENSOR_SRC%\yr_tensor_matmul_avx2.cpp" "%~dp0peak_avx2.cpp" || exit /b 1
cl %FLAGS% /MP /Fe:"%OUT%\test_tensor.exe" /Fo:"%OUT%\\" /Fd:"%OUT%\\" "%~dp0test_tensor.cpp" "%TENSOR_SRC%\yr_tensor.cpp" "%TENSOR_SRC%\yr_tensor_matmul.cpp" "%TENSOR_SRC%\yr_tensor_pool.cpp" "%ROOT%\src\core\yr_mutex.cpp" "%ROOT%\src\core\yr_time.cpp" "%ROOT%\src\core\yr_hardware.cpp" "%ROOT%\src\core\yr_log.cpp" "%ROOT%\src\core\yr_published.cpp" "%ROOT%\src\core\yr_array.cpp" "%ROOT%\src\core\yr_string.cpp" "%OUT%\avx2\*.obj" || exit /b 1

if "%MODE%"=="mut" exit /b 0
if "%MODE%"=="mmbench" (
    "%OUT%\test_tensor.exe" mmbench
    exit /b %ERRORLEVEL%
)
if "%MODE%"=="bench" (
    "%OUT%\test_tensor.exe" bench
    exit /b %ERRORLEVEL%
)
if "%MODE%"=="parbench" (
    "%OUT%\test_tensor.exe" parbench
    exit /b %ERRORLEVEL%
)
rem Twice: default thresholds, then every operation forced through the thread pool (thresholds 0).
"%OUT%\test_tensor.exe" || exit /b 1
"%OUT%\test_tensor.exe" forcepar
exit /b %ERRORLEVEL%

:ndk
if not exist "%OUT%\" mkdir "%OUT%"
set "NDK=%LOCALAPPDATA%\Android\Sdk\ndk\27.3.13750724"
"%NDK%\toolchains\llvm\prebuilt\windows-x86_64\bin\clang++.exe" --target=aarch64-linux-android28 -std=c++17 -O2 -Wall -Wextra -Wno-unused-function -static-libstdc++ -DYR_INTERNAL -DYR_NO_LOG -I"%ROOT%\src\math" -o "%OUT%\test_tensor" "%~dp0test_tensor.cpp" "%TENSOR_SRC%\yr_tensor.cpp" "%TENSOR_SRC%\yr_tensor_matmul.cpp" "%TENSOR_SRC%\yr_tensor_pool.cpp" "%ROOT%\src\core\yr_mutex.cpp" "%ROOT%\src\core\yr_time.cpp" "%ROOT%\src\core\yr_hardware.cpp" "%ROOT%\src\core\yr_log.cpp" "%ROOT%\src\core\yr_published.cpp" "%ROOT%\src\core\yr_string.cpp" "%ROOT%\src\core\yr_array.cpp" || exit /b 1
echo ndk build OK: %OUT%\test_tensor
exit /b 0
