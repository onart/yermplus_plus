@echo off
setlocal
rem STORAGE node (STRUCTURE.txt, spec-55 ST1) CPU unit test: app write folders, atomic write, read, remove. Calls MSVC directly.
rem   build.bat           MSVC /O2 /MT, then run
rem   build.bat asan      MSVC /fsanitize=address, then run
rem   build.bat clang     clang-cl from the VS install, then run

set "ROOT=%~dp0..\..\.."
for %%I in ("%ROOT%") do set "ROOT=%%~fI"
set "MODE=%~1"
if "%MODE%"=="" set "MODE=release"
set "OUT=%ROOT%\build\unit\storage\%MODE%"
if not exist "%OUT%\" mkdir "%OUT%"

rem vcvars once: skip when the caller already ran it.
if defined VCToolsInstallDir goto :have_vc
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`call "%VSWHERE%" -latest -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul 2>nul || exit /b 1
:have_vc

set "FLAGS=/nologo /std:c++17 /utf-8 /W4 /WX /permissive- /EHs-c- /D_HAS_EXCEPTIONS=0 /DYR_NO_LOG /D_CRT_SECURE_NO_WARNINGS /wd4324 /DYR_PLATFORM_WINDOWS /I"%ROOT%\src\core""
set "CC=cl"
if "%MODE%"=="release" set "FLAGS=%FLAGS% /O2 /MT"
if "%MODE%"=="asan" set "FLAGS=%FLAGS% /O1 /MT /Zi /fsanitize=address"
if "%MODE%"=="clang" (
    set "CC=%VCToolsInstallDir%..\..\Llvm\x64\bin\clang-cl.exe"
    set "FLAGS=%FLAGS% /O2 /MT"
)
"%CC%" %FLAGS% /Fe:"%OUT%\test_storage.exe" /Fo:"%OUT%\\" /Fd:"%OUT%\\" "%~dp0test_storage.cpp" "%ROOT%\src\platform\yr_storage.cpp" "%ROOT%\src\core\yr_mutex.cpp" "%ROOT%\src\core\yr_text_convert.cpp" "%ROOT%\src\core\yr_string.cpp" "%ROOT%\src\core\yr_array.cpp" "%ROOT%\src\core\yr_log.cpp" "%ROOT%\src\core\yr_published.cpp" shell32.lib ole32.lib || exit /b 1
if exist "%OUT%\scratch\" rmdir /s /q "%OUT%\scratch"
mkdir "%OUT%\scratch"
"%OUT%\test_storage.exe" "%OUT%\scratch"
set "RC=%ERRORLEVEL%"
rmdir /s /q "%OUT%\scratch"
exit /b %RC%
