@echo off
setlocal
rem SETTINGS_STORE node (STRUCTURE.txt, spec-55 ST2) CPU unit test: key-value Settings store. Calls MSVC directly.
rem   build.bat           MSVC /O2 /MT, then run
rem   build.bat asan      MSVC /fsanitize=address, then run
rem   build.bat clang     clang-cl from the VS install, then run

set "ROOT=%~dp0..\..\.."
for %%I in ("%ROOT%") do set "ROOT=%%~fI"
set "MODE=%~1"
if "%MODE%"=="" set "MODE=release"
set "OUT=%ROOT%\build\unit\settings\%MODE%"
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
rem nlohmann json.hpp is too noisy for /W4 /WX: compile it alone at /W3.
if not exist "%OUT%\deps\" mkdir "%OUT%\deps"
if not exist "%OUT%\deps\yr_json.obj" ( "%CC%" %FLAGS:/W4 /WX=/W3% /c /Fo:"%OUT%\deps\\" /Fd:"%OUT%\deps\\" "%ROOT%\src\core\yr_json.cpp" || exit /b 1 )
"%CC%" %FLAGS% /Fe:"%OUT%\test_settings.exe" /Fo:"%OUT%\\" /Fd:"%OUT%\\" "%~dp0test_settings.cpp" "%ROOT%\src\platform\yr_settings.cpp" "%ROOT%\src\platform\yr_storage.cpp" "%OUT%\deps\yr_json.obj" "%ROOT%\src\core\yr_mutex.cpp" "%ROOT%\src\core\yr_text_convert.cpp" "%ROOT%\src\core\yr_string.cpp" "%ROOT%\src\core\yr_array.cpp" "%ROOT%\src\core\yr_log.cpp" "%ROOT%\src\core\yr_published.cpp" shell32.lib ole32.lib || exit /b 1
if exist "%OUT%\scratch\" rmdir /s /q "%OUT%\scratch"
mkdir "%OUT%\scratch"
"%OUT%\test_settings.exe" "%OUT%\scratch"
set "RC=%ERRORLEVEL%"
rmdir /s /q "%OUT%\scratch"
exit /b %RC%
