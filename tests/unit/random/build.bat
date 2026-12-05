@echo off
setlocal
rem Seeded samples (spec-39 X) CPU unit test. Calls MSVC directly, separate from the engine targets.
rem   build.bat           check build: /O2, NDEBUG off (alerts log and go on; the test counts them), logs off; then run
rem   build.bat asan      same as check with /fsanitize=address
rem   build.bat mut       like check without running; used by the mutation runner with RN_SRC set
rem   build.bat ndk       Android NDK clang++ aarch64: build the executable only, no device run
rem   build.bat web       emscripten em++ (EMSDK) to a node script, then run it with emsdk's node (discrete hash must match win)
rem Set RN_SRC to take src\math from another directory (mutation copies; it needs a sibling core\ with the headers), RN_OUT for the output folder.

set "ROOT=%~dp0..\..\.."
for %%I in ("%ROOT%") do set "ROOT=%%~fI"
set "MODE=%~1"
if "%MODE%"=="" set "MODE=check"
set "OUT=%ROOT%\build\unit\random\%MODE%"
if not "%RN_OUT%"=="" set "OUT=%RN_OUT%"
if "%RN_SRC%"=="" set "RN_SRC=%ROOT%\src\math"
if not exist "%OUT%\" mkdir "%OUT%"

if "%MODE%"=="ndk" goto :ndk
if "%MODE%"=="web" goto :web

rem vcvars once: skip when the caller already ran it (mutation runner).
if defined VCToolsInstallDir goto :have_vc
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`call "%VSWHERE%" -latest -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul 2>nul || exit /b 1
:have_vc

set "FLAGS=/nologo /std:c++17 /utf-8 /W4 /permissive- /EHs-c- /D_HAS_EXCEPTIONS=0 /DYR_PLATFORM_WINDOWS /D_CRT_SECURE_NO_WARNINGS /DYR_NO_LOG /I"%RN_SRC%""
set "SRCS="%~dp0test_random.cpp" "%RN_SRC%\yr_random.cpp" "%ROOT%\src\core\yr_log.cpp" "%ROOT%\src\core\yr_published.cpp" "%ROOT%\src\core\yr_array.cpp" "%ROOT%\src\core\yr_string.cpp""
if "%MODE%"=="check" set "FLAGS=%FLAGS% /O2 /MT"
if "%MODE%"=="mut" set "FLAGS=%FLAGS% /O2 /MT"
if "%MODE%"=="asan" set "FLAGS=%FLAGS% /O1 /MT /Zi /fsanitize=address"

cl %FLAGS% /MP /Fe:"%OUT%\test_random.exe" /Fo:"%OUT%\\" /Fd:"%OUT%\\" %SRCS% || exit /b 1
if "%MODE%"=="mut" exit /b 0
"%OUT%\test_random.exe"
exit /b %ERRORLEVEL%

:ndk
set "NDK=%LOCALAPPDATA%\Android\Sdk\ndk\27.3.13750724"
"%NDK%\toolchains\llvm\prebuilt\windows-x86_64\bin\clang++.exe" --target=aarch64-linux-android28 -std=c++17 -O2 -Wall -Wextra -static-libstdc++ -DYR_NO_LOG -I"%RN_SRC%" -o "%OUT%\test_random" "%~dp0test_random.cpp" "%RN_SRC%\yr_random.cpp" "%ROOT%\src\core\yr_log.cpp" "%ROOT%\src\core\yr_published.cpp" "%ROOT%\src\core\yr_array.cpp" "%ROOT%\src\core\yr_string.cpp" || exit /b 1
echo ndk build OK: %OUT%\test_random
exit /b 0

:web
if not defined EMSDK ( echo EMSDK is not set & exit /b 1 )
set "EMCC=%EMSDK%\upstream\emscripten\em++.exe"
set "NODE="
for /d %%d in ("%EMSDK%\node\*") do if exist "%%d\bin\node.exe" set "NODE=%%d\bin\node.exe"
if not defined NODE for /d %%d in ("%EMSDK%\node\*") do if exist "%%d\node.exe" set "NODE=%%d\node.exe"
if not defined NODE ( echo node not found under %EMSDK%\node & exit /b 1 )
"%EMCC%" -std=c++17 -O2 -Wall -Wextra -fno-exceptions -DYR_NO_LOG -sENVIRONMENT=node -sEXIT_RUNTIME=1 -sALLOW_MEMORY_GROWTH=1 -I"%RN_SRC%" -o "%OUT%\test_random.js" "%~dp0test_random.cpp" "%RN_SRC%\yr_random.cpp" "%ROOT%\src\core\yr_log.cpp" "%ROOT%\src\core\yr_published.cpp" "%ROOT%\src\core\yr_array.cpp" "%ROOT%\src\core\yr_string.cpp" || exit /b 1
"%NODE%" "%OUT%\test_random.js"
exit /b %ERRORLEVEL%
