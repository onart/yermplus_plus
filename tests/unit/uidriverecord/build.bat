@echo off
setlocal
rem UI_DRIVE_RECORD node (STRUCTURE.txt, spec-66 UD2) CPU unit test: recording and replaying UI drive commands. Calls MSVC directly, GPU and window are fakes.
rem   build.bat              MSVC /O2 /MT with /DYR_UI_DRIVE=1, then run
rem   build.bat off          /DYR_UI_DRIVE=0 (switch-off build), then run
rem   build.bat autodebug    no switch, no NDEBUG: must be on
rem   build.bat autorelease  no switch, NDEBUG: must be off
rem   build.bat asan         MSVC /fsanitize=address with /DYR_UI_DRIVE=1, then run

set "ROOT=%~dp0..\..\.."
for %%I in ("%ROOT%") do set "ROOT=%%~fI"
set "MODE=%~1"
if "%MODE%"=="" set "MODE=release"
set "OUT=%ROOT%\build\unit\uidriverecord\%MODE%"
if not exist "%OUT%\" mkdir "%OUT%"

rem vcvars once: skip when the caller already ran it.
if defined VCToolsInstallDir goto :have_vc
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`call "%VSWHERE%" -latest -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul 2>nul || exit /b 1
:have_vc

set "FLAGS=/nologo /std:c++17 /utf-8 /W4 /permissive- /EHs-c- /D_HAS_EXCEPTIONS=0 /DYR_PLATFORM_WINDOWS /DYR_INTERNAL /DYR_USE_D3D11 /D_CRT_SECURE_NO_WARNINGS /MP4 /I"%ROOT%\src" /I"%ROOT%\externals""
if "%MODE%"=="release" set "FLAGS=%FLAGS% /O2 /MT /DNDEBUG /DYR_UI_DRIVE=1"
if "%MODE%"=="off" set "FLAGS=%FLAGS% /O2 /MT /DNDEBUG /DYR_UI_DRIVE=0"
if "%MODE%"=="autodebug" set "FLAGS=%FLAGS% /Od /MT /DEXPECT_BUILT=1"
if "%MODE%"=="autorelease" set "FLAGS=%FLAGS% /O2 /MT /DNDEBUG /DEXPECT_BUILT=0"
if "%MODE%"=="asan" set "FLAGS=%FLAGS% /O1 /MT /Zi /DNDEBUG /DYR_UI_DRIVE=1 /fsanitize=address"

set "SRC="%~dp0test_uidriverecord.cpp""
for %%F in (atlas binding components document draw_list drive drive_record element input registry root style syntax text_area text_field tool_components values xml) do call set "SRC=%%SRC%% "%ROOT%\src\ui\yr_ui_%%F.cpp""
for %%F in (font text_layout string_table) do call set "SRC=%%SRC%% "%ROOT%\src\font\yr_%%F.cpp""
for %%F in (array string json log published hash_map map deque time shared_ptr mutex) do call set "SRC=%%SRC%% "%ROOT%\src\core\yr_%%F.cpp""
cl %FLAGS% /Fe:"%OUT%\test_uidriverecord.exe" /Fo:"%OUT%\\" /Fd:"%OUT%\\" %SRC% || exit /b 1
"%OUT%\test_uidriverecord.exe"
exit /b %ERRORLEVEL%
