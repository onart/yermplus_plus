@echo off
rem Build the host tools into the shared tools folder (spec-50 SM2).
rem   tools.bat [tool ...]
rem
rem An app repository that holds this engine as a submodule calls this once
rem (engine\scripts\tools.bat). Each tool lands in
rem   %YERM_TOOLS_DIR%\<tool>\<hash>\bin     (default %USERPROFILE%\.yerm\tools)
rem where <hash> comes from the engine files the tool actually read
rem (inputs.txt next to bin, cmake/YrTools.cmake). A tool whose recorded
rem inputs still match this engine checkout is skipped, so app repositories
rem on different engine commits share whatever builds still fit. The build
rem tree is removed afterwards; only bin and inputs.txt stay.
rem
rem NOTE: keep this file pure ASCII (see build.bat).

setlocal
for /f "tokens=2 delims=:" %%c in ('chcp') do set "YR_CP=%%c"
chcp 65001 >nul

call "%~dp0_env.bat"
if not defined YERM_TOOLS_DIR set "YERM_TOOLS_DIR=%USERPROFILE%\.yerm\tools"
echo [tools] folder: %YERM_TOOLS_DIR%
rem The record step reads header dependencies from ninja, so Ninja + cl it is.
if defined YR_VCVARS call "%YR_VCVARS%" >nul
where ninja >nul 2>&1
if errorlevel 1 (
    echo [tools] ninja not found. Run from a developer prompt, or install Visual Studio C++ tools.
    set "YR_RC=1" & goto :finish
)

set "TOOLS=%*"
if not defined TOOLS set "TOOLS=yr_shaderc yr_fontbake yr_pack ktx yr_gltf yr_scripting"
set "YR_RC=0"
for %%t in (%TOOLS%) do (
    call :one %%t
    if errorlevel 1 (set "YR_RC=1" & goto :finish)
)
echo [tools] OK
goto :finish

rem ------------------------------------------------------------------ one tool
:one
setlocal
set "FOUND="
for /f "tokens=1,* delims==" %%a in ('cmake -DYR_TOOLS_MODE^=find -DYR_TOOL^=%~1 "-DYERM_TOOLS_DIR=%YERM_TOOLS_DIR%" -P "%YR_ROOT%\cmake\YrTools.cmake"') do (
    if "%%a"=="-- YR_TOOL_FOUND" set "FOUND=%%b"
)
if defined FOUND (
    echo [tools] %~1 up to date: %FOUND%
    endlocal & exit /b 0
)
set "B=%YERM_TOOLS_DIR%\%~1\_build"
if exist "%B%" rmdir /s /q "%B%"
echo [tools] building %~1
cmake -S "%YR_ROOT%\tools\%~1" -B "%B%" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_EXPORT_COMPILE_COMMANDS=ON
if errorlevel 1 (endlocal & exit /b 1)
cmake --build "%B%"
if errorlevel 1 (endlocal & exit /b 1)
cmake -DYR_TOOLS_MODE=record -DYR_TOOL=%~1 "-DYR_BUILD=%B%" "-DYERM_TOOLS_DIR=%YERM_TOOLS_DIR%" -P "%YR_ROOT%\cmake\YrTools.cmake"
if errorlevel 1 (endlocal & exit /b 1)
rmdir /s /q "%B%"
endlocal & exit /b 0

:finish
if not defined YR_NO_PAUSE echo %CMDCMDLINE% | find /i "%~nx0" >nul && (echo.& pause)
if defined YR_CP chcp %YR_CP% >nul
exit /b %YR_RC%
