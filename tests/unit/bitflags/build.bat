@echo off
setlocal
rem BitFlags (spec-14 F) unit test. Header only: most checks are static_assert, so a successful compile is most of the test.
rem   build.bat           MSVC /O2, then run
rem   build.bat asan      MSVC /fsanitize=address, then run
rem   build.bat clang     clang-cl from the VS install, then run
rem   build.bat ndk       Android NDK clang++ aarch64, compile only (no device run)
rem   build.bat mut       like release without running; used by the mutation runner with BITFLAGS_SRC and MUT_OUT set
rem Set BITFLAGS_SRC to take yr_bitflags.h from another directory (mutation copies).
rem A header-only mutant cannot be switched at run time (most checks are static_assert), so each mutant is its own
rem header copy and its own compile; a mutant is caught when the compile hits a static_assert or the run fails.

set "ROOT=%~dp0..\..\.."
for %%I in ("%ROOT%") do set "ROOT=%%~fI"
set "MODE=%~1"
if "%MODE%"=="" set "MODE=release"
set "OUT=%ROOT%\build\unit\bitflags\%MODE%"
if "%BITFLAGS_SRC%"=="" set "BITFLAGS_SRC=%ROOT%\src\core"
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

set "FLAGS=/nologo /std:c++17 /utf-8 /W4 /WX /permissive- /EHs-c- /D_HAS_EXCEPTIONS=0 /I"%BITFLAGS_SRC%""
set "CC=cl"
if "%MODE%"=="release" set "FLAGS=%FLAGS% /O2 /MT"
if "%MODE%"=="mut" set "FLAGS=%FLAGS% /O2 /MT"
if "%MODE%"=="asan" set "FLAGS=%FLAGS% /O1 /MT /Zi /fsanitize=address"
if "%MODE%"=="clang" (
    set "CC=%VCToolsInstallDir%..\..\Llvm\x64\bin\clang-cl.exe"
    set "FLAGS=%FLAGS% /O2 /MT"
)
"%CC%" %FLAGS% /Fe:"%OUT%\test_bitflags.exe" /Fo:"%OUT%\\" /Fd:"%OUT%\\" "%~dp0test_bitflags.cpp" || exit /b 1
if "%MODE%"=="mut" exit /b 0
"%OUT%\test_bitflags.exe"
exit /b %ERRORLEVEL%

:ndk
set "NDK=%LOCALAPPDATA%\Android\Sdk\ndk\27.3.13750724"
"%NDK%\toolchains\llvm\prebuilt\windows-x86_64\bin\clang++.exe" --target=aarch64-linux-android28 -std=c++17 -O2 -Wall -Wextra -Werror -I"%BITFLAGS_SRC%" -c "%~dp0test_bitflags.cpp" -o "%OUT%\test_bitflags.o" || exit /b 1
echo ndk compile OK
exit /b 0
