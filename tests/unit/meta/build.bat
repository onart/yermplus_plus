@echo off
setlocal
rem Template helpers (yr_tmp.h) and typeId (yr_type_id.h) CPU unit test. Mostly static_assert; a second TU checks typeId across translation units.
rem   build.bat           MSVC /O2 /MT, then run
rem   build.bat asan      MSVC /O1 /fsanitize=address, then run
rem   build.bat clang     clang-cl from the VS install, then run

set "ROOT=%~dp0..\..\.."
for %%I in ("%ROOT%") do set "ROOT=%%~fI"
set "MODE=%~1"
if "%MODE%"=="" set "MODE=release"
set "OUT=%ROOT%\build\unit\meta\%MODE%"
if not exist "%OUT%\" mkdir "%OUT%"

rem vcvars once: skip when the caller already ran it.
if defined VCToolsInstallDir goto :have_vc
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`call "%VSWHERE%" -latest -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul 2>nul || exit /b 1
:have_vc

set "FLAGS=/nologo /std:c++17 /utf-8 /W4 /WX /permissive- /EHs-c- /D_HAS_EXCEPTIONS=0 /DYR_NO_LOG /D_CRT_SECURE_NO_WARNINGS /wd4324 /I"%ROOT%\src\core""
set "CC=cl"
set "MP=/MP"
if "%MODE%"=="release" set "FLAGS=%FLAGS% /O2 /MT"
if "%MODE%"=="asan" set "FLAGS=%FLAGS% /O1 /MT /Zi /fsanitize=address"
if "%MODE%"=="clang" (
    set "CC=%VCToolsInstallDir%..\..\Llvm\x64\bin\clang-cl.exe"
    set "FLAGS=%FLAGS% /O2 /MT"
    set "MP="
)
"%CC%" %FLAGS% %MP% /Fe:"%OUT%\test_meta.exe" /Fo:"%OUT%\\" /Fd:"%OUT%\\" "%~dp0test_meta.cpp" "%~dp0meta_tu2.cpp" || exit /b 1
"%OUT%\test_meta.exe"
exit /b %ERRORLEVEL%
