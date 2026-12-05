@echo off
setlocal
rem Vector trace core (spec-43 VT) CPU unit test. Calls MSVC directly, separate from the engine and the CLI tool.
rem   build.bat           check build: /O2, NDEBUG off, logs off; then run
rem   build.bat asan      same as check with /fsanitize=address
rem   build.bat mut       like check without running; used by the mutation runner with VT_SRC set
rem   build.bat perf      /O2 NDEBUG, run the 4096^2 timing (not part of the default test)
rem   build.bat ndk       Android NDK clang++ aarch64: build the executable only (the core goes into the android app later)
rem Set VT_SRC to take tools\yr_vectrace\core from another directory (mutation copies), VT_OUT for the output folder.

set "ROOT=%~dp0..\..\.."
for %%I in ("%ROOT%") do set "ROOT=%%~fI"
set "MODE=%~1"
if "%MODE%"=="" set "MODE=check"
set "OUT=%ROOT%\build\unit\vectrace\%MODE%"
if not "%VT_OUT%"=="" set "OUT=%VT_OUT%"
if "%VT_SRC%"=="" set "VT_SRC=%ROOT%\tools\yr_vectrace\core"
if not exist "%OUT%\" mkdir "%OUT%"
set "CORE=%ROOT%\src\core"

if "%MODE%"=="ndk" goto :ndk

rem vcvars once: skip when the caller already ran it (mutation runner).
if defined VCToolsInstallDir goto :have_vc
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`call "%VSWHERE%" -latest -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul 2>nul || exit /b 1
:have_vc

set "FLAGS=/nologo /std:c++17 /utf-8 /W4 /permissive- /EHs-c- /D_HAS_EXCEPTIONS=0 /DYR_PLATFORM_WINDOWS /D_CRT_SECURE_NO_WARNINGS /DYR_NO_LOG /I"%VT_SRC%" /I"%CORE%""
set "SRCS="%~dp0test_vectrace.cpp" "%VT_SRC%\yr_vectrace.cpp" "%CORE%\yr_log.cpp" "%CORE%\yr_published.cpp" "%CORE%\yr_array.cpp" "%CORE%\yr_string.cpp" "%CORE%\yr_time.cpp""
if "%MODE%"=="check" set "FLAGS=%FLAGS% /O2 /MT"
if "%MODE%"=="mut" set "FLAGS=%FLAGS% /O2 /MT"
if "%MODE%"=="perf" set "FLAGS=%FLAGS% /O2 /MT /DNDEBUG"
if "%MODE%"=="asan" set "FLAGS=%FLAGS% /O1 /MT /Zi /fsanitize=address"

cl %FLAGS% /MP /Fe:"%OUT%\test_vectrace.exe" /Fo:"%OUT%\\" /Fd:"%OUT%\\" %SRCS% || exit /b 1
if "%MODE%"=="mut" exit /b 0
if "%MODE%"=="perf" ( "%OUT%\test_vectrace.exe" perf & exit /b %ERRORLEVEL% )
"%OUT%\test_vectrace.exe"
exit /b %ERRORLEVEL%

:ndk
set "NDK=%LOCALAPPDATA%\Android\Sdk\ndk\27.3.13750724"
"%NDK%\toolchains\llvm\prebuilt\windows-x86_64\bin\clang++.exe" --target=aarch64-linux-android28 -std=c++17 -O2 -Wall -Wextra -fno-exceptions -static-libstdc++ -DYR_NO_LOG -DYR_PLATFORM_ANDROID -I"%VT_SRC%" -I"%CORE%" -o "%OUT%\test_vectrace" "%~dp0test_vectrace.cpp" "%VT_SRC%\yr_vectrace.cpp" "%CORE%\yr_log.cpp" "%CORE%\yr_published.cpp" "%CORE%\yr_array.cpp" "%CORE%\yr_string.cpp" "%CORE%\yr_time.cpp" -llog || exit /b 1
echo ndk build OK: %OUT%\test_vectrace
exit /b 0
