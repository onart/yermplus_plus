@echo off
setlocal enabledelayedexpansion
rem Depth load slots (spec-09c RT4b) shader tool unit test: bake the fixtures with yr_shaderc, then read the layouts back.
rem   build.bat           MSVC /O2, then run
rem   build.bat asan      MSVC /fsanitize=address, then run
rem Needs build\tools\yr_shaderc\bin\yr_shaderc.exe (scripts\build.bat builds it). Set YR_SHADERC to use another shaderc
rem (mutation copies of the tool).

set "ROOT=%~dp0..\..\.."
for %%I in ("%ROOT%") do set "ROOT=%%~fI"
set "MODE=%~1"
if "%MODE%"=="" set "MODE=release"
set "OUT=%ROOT%\build\unit\depthload\%MODE%"
if not "%MUT_OUT%"=="" set "OUT=%MUT_OUT%"
if not exist "%OUT%\" mkdir "%OUT%"
if "%YR_SHADERC%"=="" set "YR_SHADERC=%ROOT%\build\tools\yr_shaderc\bin\yr_shaderc.exe"

rem Bake: these must succeed.
for %%S in (good.frag) do (
    "%YR_SHADERC%" "%~dp0%%S" -o "%OUT%\%%~nS.yrsh" > "%OUT%\%%~nS.log" 2>&1
    if errorlevel 1 (
        echo bake failed: %%S
        type "%OUT%\%%~nS.log"
        exit /b 1
    )
)
rem These must be refused by the layout check itself: each message carries its own ASCII tag (a later stage may also refuse,
rem which would hide a layout check that let the shader through).
set /a REFUSED=0
call :refuse form "(set, binding)"
call :refuse dup "duplicate"
call :refuse unused "unused"
call :refuse sampler "float texture2D"
call :refuse integer "float texture2D"

rem vcvars once: skip when the caller already ran it (mutation runner).
if defined VCToolsInstallDir goto :have_vc
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`call "%VSWHERE%" -latest -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul 2>nul || exit /b 1
:have_vc

set "FLAGS=/nologo /std:c++17 /utf-8 /W4 /WX /permissive- /EHs-c- /D_HAS_EXCEPTIONS=0 /D_CRT_SECURE_NO_WARNINGS /I"%ROOT%\src\shaders""
if "%MODE%"=="release" set "FLAGS=%FLAGS% /O2 /MT"
if "%MODE%"=="asan" set "FLAGS=%FLAGS% /O1 /MT /Zi /fsanitize=address"
cl %FLAGS% /Fe:"%OUT%\test_depthload.exe" /Fo:"%OUT%\\" /Fd:"%OUT%\\" "%~dp0test_depthload.cpp" "%ROOT%\src\core\yr_string.cpp" "%ROOT%\src\core\yr_log.cpp" "%ROOT%\src\core\yr_published.cpp" || exit /b 1
"%OUT%\test_depthload.exe" "%OUT%" 5 %REFUSED%
exit /b %ERRORLEVEL%

:refuse
"%YR_SHADERC%" "%~dp0%~1.frag" -o "%OUT%\%~1.yrsh" > "%OUT%\%~1.log" 2>&1
if errorlevel 1 (
    findstr /c:%2 "%OUT%\%~1.log" >nul && set /a REFUSED+=1
)
exit /b 0
