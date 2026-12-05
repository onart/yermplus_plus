@echo off
setlocal enabledelayedexpansion
rem Texture table shader tool unit test (spec-34 IBc/IBd): bakes good.frag with yr_shaderc and checks its container (test_tableshader.cpp),
rem and checks that the tool refuses each bad source with its reason tag.
rem   build.bat           MSVC /O2 /MT, then run
rem   build.bat asan      MSVC /fsanitize=address, then run
set "ROOT=%~dp0..\..\.."
for %%I in ("%ROOT%") do set "ROOT=%%~fI"
set "MODE=%~1"
if "%MODE%"=="" set "MODE=release"
set "OUT=%ROOT%\build\unit\tableshader\%MODE%"
if not "%MUT_OUT%"=="" set "OUT=%MUT_OUT%"
if not exist "%OUT%\" mkdir "%OUT%"
if "%YR_SHADERC%"=="" set "YR_SHADERC=%ROOT%\build\tools\yr_shaderc\bin\yr_shaderc.exe"
for %%S in (good.frag) do (
    "%YR_SHADERC%" "%~dp0%%S" -o "%OUT%\%%~nS.yrsh" > "%OUT%\%%~nS.log" 2>&1
    if errorlevel 1 (
        echo bake failed: %%S
        type "%OUT%\%%~nS.log"
        exit /b 1
    )
)
set /a REFUSED=0
call :refuse nopragma "(no pragma)"
call :refuse onlypragma "(no table)"
call :refuse mixed "(table shares a set)"
call :refuse binding1 "binding = 0"
call :refuse raw "+ YR_TEXTURE_TABLE"
call :refuse integer "float texture2D"
call :refuse array "texture2D(2D"

rem vcvars once: skip when the caller already ran it (mutation runner).
if defined VCToolsInstallDir goto :have_vc
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`call "%VSWHERE%" -latest -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul 2>nul || exit /b 1
:have_vc

set "FLAGS=/nologo /std:c++17 /utf-8 /W4 /WX /permissive- /EHs-c- /D_HAS_EXCEPTIONS=0 /D_CRT_SECURE_NO_WARNINGS /I"%ROOT%\src\shaders""
if "%MODE%"=="release" set "FLAGS=%FLAGS% /O2 /MT"
if "%MODE%"=="asan" set "FLAGS=%FLAGS% /O1 /MT /Zi /fsanitize=address"
cl %FLAGS% /Fe:"%OUT%\test_tableshader.exe" /Fo:"%OUT%\\" /Fd:"%OUT%\\" "%~dp0test_tableshader.cpp" "%ROOT%\src\core\yr_string.cpp" "%ROOT%\src\core\yr_log.cpp" "%ROOT%\src\core\yr_published.cpp" || exit /b 1
"%OUT%\test_tableshader.exe" "%OUT%" 7 %REFUSED%
exit /b %ERRORLEVEL%

:refuse
"%YR_SHADERC%" "%~dp0%~1.frag" -o "%OUT%\%~1.yrsh" > "%OUT%\%~1.log" 2>&1
if errorlevel 1 (
    findstr /c:%2 "%OUT%\%~1.log" >nul && set /a REFUSED+=1
    findstr /c:%2 "%OUT%\%~1.log" >nul || echo refused without the reason tag %2: %~1
) else (
    echo not refused: %~1
)
exit /b 0
