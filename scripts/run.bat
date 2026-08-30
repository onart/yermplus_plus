@echo off
rem Run one target. Does not build.
rem   run.bat <target> [Debug|Release]
rem
rem NOTE: keep this file pure ASCII (see the note in build.bat).

setlocal

rem Remember the console codepage so it can be put back on exit. This must
rem sit inside setlocal, otherwise a nested build.bat overwrites the value
rem its caller saved.
for /f "tokens=2 delims=:" %%c in ('chcp') do set "YR_CP=%%c"
chcp 65001 >nul

call "%~dp0_env.bat"
call "%~dp0_targets.bat"

pushd "%YR_ROOT%"

set "TARGET=%~1"
set "CONFIG=%~2"
if not defined CONFIG set "CONFIG=Debug"

rem Preset names are lowercase.
set "CFG="
if /i "%CONFIG%"=="Debug"   (set "CONFIG=Debug"   & set "CFG=debug")
if /i "%CONFIG%"=="Release" (set "CONFIG=Release" & set "CFG=release")
if not defined CFG (
    echo [run] config must be Debug or Release: %CONFIG%
    set "RC=1" ^& goto :finish
)

if not defined TARGET goto :usage
if /i "%TARGET%"=="-h"     goto :usage
if /i "%TARGET%"=="--help" goto :usage

echo %TARGET% | findstr /b /c:"win-" /c:"web-" /c:"android-" >nul || set "TARGET=win-%TARGET%"

echo %YR_TARGETS_ALL% | findstr /c:"%TARGET%" >nul
if errorlevel 1 (
    echo [run] unknown target: %TARGET%
    goto :usage
)

if /i "%TARGET:~0,4%"=="win-"     goto :run_win
if /i "%TARGET:~0,4%"=="web-"     goto :run_web
if /i "%TARGET:~0,8%"=="android-" goto :run_android
goto :usage

rem ------------------------------------------------------------------ windows
:run_win
set "BACKEND=%TARGET:win-=%"
set "EXE=%YR_ROOT%\build\windows-%CFG%\bin\%CONFIG%\yerm_%BACKEND%.exe"
if not exist "%EXE%" (
    echo [run] not built: %EXE%
    echo [run] run "build.bat %TARGET% %CONFIG%" first.
    set "RC=1" & goto :finish
)
echo ---------------------------------------------------------------- %TARGET% [%CONFIG%]
"%EXE%"
set "RC=%ERRORLEVEL%"
echo ---------------------------------------------------------------- exit %RC%
goto :finish

rem ------------------------------------------------------------------ web
rem wasm will not load over file://, so serve locally and open a browser.
:run_web
set "BACKEND=%TARGET:web-=%"
set "DIR=%YR_ROOT%\build\web-%CFG%\bin\%CONFIG%"
if not defined YR_WEB_PORT set "YR_WEB_PORT=8791"
if not exist "%DIR%\yerm_%BACKEND%.html" (
    echo [run] not built: %DIR%\yerm_%BACKEND%.html
    echo [run] run "build.bat %TARGET% %CONFIG%" first.
    set "RC=1" & goto :finish
)
where python >nul 2>&1 || (echo [run] python is required. & set "RC=1" & goto :finish)
echo [run] http://localhost:%YR_WEB_PORT%/yerm_%BACKEND%.html   (Ctrl+C to stop)
start "" "http://localhost:%YR_WEB_PORT%/yerm_%BACKEND%.html"
pushd "%DIR%"
python -m http.server %YR_WEB_PORT% --bind 127.0.0.1
popd
set "RC=0" & goto :finish

rem ------------------------------------------------------------------ android
:run_android
set "BACKEND=%TARGET:android-=%"
set "APK="
for /f "delims=" %%f in ('dir /b /s "%YR_ROOT%\android\app\build\outputs\apk\%BACKEND%\*.apk" 2^>nul') do set "APK=%%f"
if not defined APK (
    echo [run] no apk. run "build.bat %TARGET% %CONFIG%" first.
    set "RC=1" & goto :finish
)
where adb >nul 2>&1 || (echo [run] adb not found in PATH. & set "RC=1" & goto :finish)
echo [run] install %APK%
adb install -r "%APK%" || (set "RC=1" & goto :finish)
adb shell am start -n onart.yermplus/onart.yermplus.MainActivity || (set "RC=1" & goto :finish)
echo [run] logcat   (Ctrl+C to stop)
adb logcat -s yerm
set "RC=0" & goto :finish

rem ------------------------------------------------------------------
:usage
echo.
echo   run.bat ^<target^> [Debug^|Release]
echo.
echo   windows : %YR_TARGETS_WIN%      runs the executable
echo   web     : %YR_TARGETS_WEB%      serves locally and opens a browser
echo   android : %YR_TARGETS_ANDROID%  adb install + am start + logcat
echo.
set "RC=1"

:finish
popd
rem Pause only when launched by double-click. Set YR_NO_PAUSE to never pause.
if not defined YR_NO_PAUSE echo %CMDCMDLINE% | find /i "%~nx0" >nul && (echo.& pause)
if defined YR_CP chcp %YR_CP% >nul
exit /b %RC%
