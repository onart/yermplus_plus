@echo off
setlocal
rem CONTAINERS node (STRUCTURE.txt) CPU unit test: Array/InlineArray/CowArray, String/StringView/StringHash, HashMap/HashSet,
rem Map/Set/MultiMap, Deque, Piecewise, PtrMap, TicketVector, Pair. Fixed-seed random op sequences mirrored against std containers,
rem plus edge cases; a counting element type catches leaks and double destroys. One exe from several translation units.
rem   build.bat           MSVC /O2 /MT (NDEBUG off: alerts are counted, logs off), then run
rem   build.bat asan      MSVC /O1 /fsanitize=address, then run
rem   build.bat clang     clang-cl from the VS install, then run
rem Set YR_STOP_FIRST=1 to stop at the first failed check.

set "ROOT=%~dp0..\..\.."
for %%I in ("%ROOT%") do set "ROOT=%%~fI"
set "MODE=%~1"
if "%MODE%"=="" set "MODE=release"
set "OUT=%ROOT%\build\unit\containers\%MODE%"
set "SRC=%ROOT%\src\core"
if not exist "%OUT%\" mkdir "%OUT%"

rem vcvars once: skip when the caller already ran it.
if defined VCToolsInstallDir goto :have_vc
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`call "%VSWHERE%" -latest -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul 2>nul || exit /b 1
:have_vc

set "FLAGS=/nologo /std:c++17 /utf-8 /W4 /WX /permissive- /EHs-c- /D_HAS_EXCEPTIONS=0 /DYR_NO_LOG /D_CRT_SECURE_NO_WARNINGS /wd4324 /I"%SRC%""
set "CC=cl"
set "MP=/MP"
if "%MODE%"=="release" set "FLAGS=%FLAGS% /O2 /MT"
if "%MODE%"=="asan" set "FLAGS=%FLAGS% /O1 /MT /Zi /fsanitize=address"
if "%MODE%"=="clang" (
    set "CC=%VCToolsInstallDir%..\..\Llvm\x64\bin\clang-cl.exe"
    set "FLAGS=%FLAGS% /O2 /MT"
    set "MP="
)

set "TESTS="%~dp0test_containers.cpp" "%~dp0test_array.cpp" "%~dp0test_string.cpp" "%~dp0test_hash_map.cpp" "%~dp0test_map.cpp" "%~dp0test_deque.cpp" "%~dp0test_misc.cpp""
set "CORE="%SRC%\yr_array.cpp" "%SRC%\yr_string.cpp" "%SRC%\yr_hash_map.cpp" "%SRC%\yr_map.cpp" "%SRC%\yr_deque.cpp" "%SRC%\yr_ticket_vector.cpp" "%SRC%\yr_log.cpp" "%SRC%\yr_published.cpp""
"%CC%" %FLAGS% %MP% /Fe:"%OUT%\test_containers.exe" /Fo:"%OUT%\\" /Fd:"%OUT%\\" %TESTS% %CORE% || exit /b 1
"%OUT%\test_containers.exe"
exit /b %ERRORLEVEL%
