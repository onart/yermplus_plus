@echo off
setlocal
rem Timeline (spec-41 TL1 player, TL2 component on ECS Manager, TL3 behavior leaf/blackboard, TL4 JSON asset; src/scene/yr_timeline*) CPU unit tests, no GPU. Calls MSVC directly, separate from the engine targets.
rem   build.bat           MSVC /O2 /MT, then run
rem   build.bat asan      MSVC /fsanitize=address, then run
rem   build.bat clang     clang-cl from the VS install, then run

set "ROOT=%~dp0..\..\.."
for %%I in ("%ROOT%") do set "ROOT=%%~fI"
set "MODE=%~1"
if "%MODE%"=="" set "MODE=release"
set "OUT=%ROOT%\build\unit\timeline\%MODE%"
if not exist "%OUT%\" mkdir "%OUT%"

rem vcvars once: skip when the caller already ran it.
if defined VCToolsInstallDir goto :have_vc
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`call "%VSWHERE%" -latest -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul 2>nul || exit /b 1
:have_vc

set "FLAGS=/nologo /std:c++17 /utf-8 /W4 /permissive- /EHs-c- /D_HAS_EXCEPTIONS=0 /DYR_NO_LOG /D_CRT_SECURE_NO_WARNINGS /DYR_PLATFORM_WINDOWS /I"%ROOT%\src\core" /I"%ROOT%\externals""
set "CC=cl"
if "%MODE%"=="release" set "FLAGS=%FLAGS% /O2 /MT"
if "%MODE%"=="asan" set "FLAGS=%FLAGS% /O1 /MT /Zi /fsanitize=address"
if "%MODE%"=="clang" (
    set "CC=%VCToolsInstallDir%..\..\Llvm\x64\bin\clang-cl.exe"
    set "FLAGS=%FLAGS% /O2 /MT"
)
"%CC%" %FLAGS% /Fe:"%OUT%\test_timeline.exe" /Fo:"%OUT%\\" /Fd:"%OUT%\\" "%~dp0test_timeline.cpp" "%ROOT%\src\scene\yr_timeline.cpp" "%ROOT%\src\core\yr_array.cpp" "%ROOT%\src\core\yr_log.cpp" "%ROOT%\src\core\yr_published.cpp" "%ROOT%\src\core\yr_string.cpp" || exit /b 1
"%OUT%\test_timeline.exe" || exit /b 1
rem TL2: TimelineComponent on the ECS Manager (generic update + scheduler).
"%CC%" %FLAGS% /Fe:"%OUT%\test_timeline_component.exe" /Fo:"%OUT%\\" /Fd:"%OUT%\\" "%~dp0test_timeline_component.cpp" "%ROOT%\src\scene\yr_timeline.cpp" "%ROOT%\src\core\yr_generic_update.cpp" "%ROOT%\src\core\yr_update.cpp" "%ROOT%\src\core\yr_frame_stats.cpp" "%ROOT%\src\core\yr_system.cpp" "%ROOT%\src\core\yr_time.cpp" "%ROOT%\src\core\yr_mutex.cpp" "%ROOT%\src\core\yr_array.cpp" "%ROOT%\src\core\yr_log.cpp" "%ROOT%\src\core\yr_published.cpp" "%ROOT%\src\core\yr_string.cpp" || exit /b 1
"%OUT%\test_timeline_component.exe" || exit /b 1
rem TL3: TimelineLeaf (behavior tree leaf) and TimelineBoard (blackboard binding).
"%CC%" %FLAGS% /Fe:"%OUT%\test_timeline_behavior.exe" /Fo:"%OUT%\\" /Fd:"%OUT%\\" "%~dp0test_timeline_behavior.cpp" "%ROOT%\src\scene\yr_timeline.cpp" "%ROOT%\src\core\yr_behavior.cpp" "%ROOT%\src\core\yr_generic_update.cpp" "%ROOT%\src\core\yr_update.cpp" "%ROOT%\src\core\yr_frame_stats.cpp" "%ROOT%\src\core\yr_system.cpp" "%ROOT%\src\core\yr_time.cpp" "%ROOT%\src\core\yr_mutex.cpp" "%ROOT%\src\core\yr_array.cpp" "%ROOT%\src\core\yr_log.cpp" "%ROOT%\src\core\yr_published.cpp" "%ROOT%\src\core\yr_string.cpp" "%ROOT%\src\core\yr_hash_map.cpp" "%ROOT%\src\core\yr_map.cpp" "%ROOT%\src\core\yr_deque.cpp" "%ROOT%\src\math\yr_random.cpp" || exit /b 1
"%OUT%\test_timeline_behavior.exe" || exit /b 1
rem TL4: TimelineAsset (JSON) parse, attach, loader hooks; sub timelines attached by hand (no pack).
"%CC%" %FLAGS% /Fe:"%OUT%\test_timeline_asset.exe" /Fo:"%OUT%\\" /Fd:"%OUT%\\" "%~dp0test_timeline_asset.cpp" "%ROOT%\src\scene\yr_timeline.cpp" "%ROOT%\src\scene\yr_timeline_asset.cpp" "%ROOT%\src\core\yr_json.cpp" "%ROOT%\src\core\yr_array.cpp" "%ROOT%\src\core\yr_log.cpp" "%ROOT%\src\core\yr_published.cpp" "%ROOT%\src\core\yr_string.cpp" "%ROOT%\src\core\yr_hash_map.cpp" || exit /b 1
"%OUT%\test_timeline_asset.exe"
exit /b %ERRORLEVEL%
