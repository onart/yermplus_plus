@echo off
rem Build every target this machine can produce, then summarize.
rem A failing target does not stop the rest; the exit code is non-zero if any failed.
rem   build_all.bat [Debug|Release]
rem
rem NOTE: keep this file pure ASCII (see the note in build.bat).

setlocal enabledelayedexpansion

rem Remember the console codepage so it can be put back on exit. This must
rem sit inside setlocal, otherwise the nested build.bat overwrites it.
for /f "tokens=2 delims=:" %%c in ('chcp') do set "YR_CP=%%c"
chcp 65001 >nul

call "%~dp0_env.bat"
call "%~dp0_targets.bat"

pushd "%YR_ROOT%"

set "CONFIG=%~1"
if not defined CONFIG set "CONFIG=Debug"

rem Suppress the child pause so the loop does not stop at every target.
set "YR_NO_PAUSE=1"

set "OK="
set "FAIL="

for %%t in (%YR_TARGETS_ALL%) do (
    echo.
    echo ================================================================ %%t [%CONFIG%]
    call "%~dp0build.bat" %%t %CONFIG%
    if !ERRORLEVEL! equ 0 (
        set "OK=!OK! %%t"
    ) else (
        set "FAIL=!FAIL! %%t"
    )
)

echo.
echo ================================================================ summary [%CONFIG%]
if defined OK   echo   ok     :!OK!
if defined FAIL echo   failed :!FAIL!
if defined FAIL (set "RC=1") else (set "RC=0")

rem From here on it is this script's own exit, so allow the pause again.
set "YR_NO_PAUSE="

:finish
popd
if not defined YR_NO_PAUSE echo %CMDCMDLINE% | find /i "%~nx0" >nul && (echo.& pause)
if defined YR_CP chcp %YR_CP% >nul
exit /b %RC%
