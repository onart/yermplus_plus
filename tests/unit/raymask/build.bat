@echo off
setlocal
rem Ray shadow mask CPU model (spec-09d RTD-c) unit test. Header only (yr_raymask_model.h).
rem   build.bat           MSVC /O2, then run
rem   build.bat asan      MSVC /fsanitize=address, then run
rem   build.bat clang     clang-cl from the VS install, then run
rem   build.bat ndk       Android NDK clang++ aarch64 build: build only, run on the device with adb
rem   build.bat mut       like release without running; used by the mutation runner with RAYMASK_SRC and MUT_OUT set
rem Set RAYMASK_SRC to take test_raymask.cpp + yr_raymask_model.h from another directory (mutation copies: the quoted include
rem looks beside the .cpp first, so the copy holds both).
rem Each mutant is its own header copy and its own compile; a mutant is caught when the run fails.

set "ROOT=%~dp0..\..\.."
for %%I in ("%ROOT%") do set "ROOT=%%~fI"
set "MODE=%~1"
if "%MODE%"=="" set "MODE=release"
set "OUT=%ROOT%\build\unit\raymask\%MODE%"
if "%RAYMASK_SRC%"=="" set "RAYMASK_SRC=%~dp0."
rem Mutation copies build side by side, each into its own MUT_OUT.
if not "%MUT_OUT%"=="" set "OUT=%MUT_OUT%"
if not exist "%OUT%\" mkdir "%OUT%"

if "%MODE%"=="ndk" goto :ndk

rem vcvars once: skip when the caller already ran it (mutation runner).
if defined VCToolsInstallDir goto :have_vc
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`call "%VSWHERE%" -latest -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul 2>nul || exit /b 1
:have_vc

set "FLAGS=/nologo /std:c++17 /utf-8 /W4 /WX /permissive- /EHs-c- /D_HAS_EXCEPTIONS=0 /I"%RAYMASK_SRC%" /I"%~dp0.""
set "CC=cl"
if "%MODE%"=="release" set "FLAGS=%FLAGS% /O2 /MT"
if "%MODE%"=="mut" set "FLAGS=%FLAGS% /O2 /MT"
if "%MODE%"=="asan" set "FLAGS=%FLAGS% /O1 /MT /Zi /fsanitize=address"
if "%MODE%"=="clang" (
    set "CC=%VCToolsInstallDir%..\..\Llvm\x64\bin\clang-cl.exe"
    set "FLAGS=%FLAGS% /O2 /MT"
)
"%CC%" %FLAGS% /Fe:"%OUT%\test_raymask.exe" /Fo:"%OUT%\\" /Fd:"%OUT%\\" "%RAYMASK_SRC%\test_raymask.cpp" "%ROOT%\src\core\yr_array.cpp" "%ROOT%\src\core\yr_map.cpp" "%ROOT%\src\core\yr_string.cpp" "%ROOT%\src\core\yr_log.cpp" "%ROOT%\src\core\yr_published.cpp" || exit /b 1
if "%MODE%"=="mut" exit /b 0
"%OUT%\test_raymask.exe"
exit /b %ERRORLEVEL%

:ndk
set "NDK=%LOCALAPPDATA%\Android\Sdk\ndk\27.3.13750724"
"%NDK%\toolchains\llvm\prebuilt\windows-x86_64\bin\clang++.exe" --target=aarch64-linux-android28 -std=c++17 -O2 -Wall -Wextra -Werror -static-libstdc++ -I"%RAYMASK_SRC%" -I"%~dp0." -o "%OUT%\test_raymask" "%RAYMASK_SRC%\test_raymask.cpp" "%ROOT%\src\core\yr_array.cpp" "%ROOT%\src\core\yr_map.cpp" "%ROOT%\src\core\yr_string.cpp" "%ROOT%\src\core\yr_log.cpp" "%ROOT%\src\core\yr_published.cpp" -llog || exit /b 1
echo ndk build OK: %OUT%\test_raymask
exit /b 0
