@echo off
rem Run one GPU test block on android Vulkan and GLES3, twice each, and compare
rem the images (spec-04n G8d). Does not build the APKs; build them first:
rem   android\gradlew.bat -p android assembleVulkanDebug assembleGles3Debug -Pyrgputest
rem (output in android\app\build-gputest\, package onart.yermplus.gputest)
rem YR_GPUTEST_APP=gputest_wait runs the wait-mode test app instead (spec-49 EL4,
rem -Pyrgputestwait, android\app\build-gputestwait\, package onart.yermplus.gputestwait).
rem
rem   gputest_android.bat <block> [WxH] [frames] [Debug|Release]
rem
rem Each run: clear the old results, am start -S with the intent extra yr_args,
rem wait until the app leaves gputest_exit.txt (YR_GPUTEST_TIMEOUT seconds,
rem default 120), adb pull the app's external files gputest\ folder, then
rem am force-stop. The screen may be off and locked: the test makes no present
rem node, so losing the surface does not stop the loop (S23, spec-04o G8e).
rem Output: build\gputest\<block>_<WxH>_android\run1, run2 and diff_*.png.
rem Checks: every run exits 0, run2 equals run1 (exact), and when
rem build\gputest\<block>_<WxH>\run1 holds a Windows vulkan result, each android
rem image matches it (same variables and defaults as gputest_web.bat, plus
rem sprite TOL 1 - S23 rounds the blended/alpha-128 pixels one step apart from
rem windows vulkan; subpass, deferred TOL 1, lighting_tm, deferred_tm TOL 3,
rem lighting TOL 0.01, gbuffer TOL 0.04 - S23 float math in the lighting and
rem tone map rounds apart from windows vulkan, measured 2026-11-08).
rem Pick a device with ANDROID_SERIAL. YR_GPUTEST_ENV="NAME=VALUE [NAME=VALUE ...]"
rem passes each pair as --env to the app (set before graphics start, e.g.
rem YR_LIGHT_CLUSTERS=1 or YR_CHAIN_UNMERGED=1). Each run also saves
rem adb logcat -s yerm (block output, YR_LOG) as <run>\logcat_<backend>.txt.
rem Exit code: 0 all good, 1 something failed.
rem The whole run holds the GPU test lock (spec-04p G8f) through
rem build\tools\yr_gpulock (built when missing). Set YR_GPUTEST_LOCK_ARGS to
rem pass --lock-timeout N (default 600) or --no-wait to it.
rem
rem NOTE: keep this file pure ASCII (see the note in _env.bat).

setlocal EnableDelayedExpansion

for /f "tokens=2 delims=:" %%c in ('chcp') do set "YR_CP=%%c"
chcp 65001 >nul

call "%~dp0_env.bat"

set "BLOCK=%~1"
set "SIZE=%~2"
set "FRAMES=%~3"
set "CONFIG=%~4"
if not defined BLOCK goto :usage
if /i "%BLOCK%"=="-h"     goto :usage
if /i "%BLOCK%"=="--help" goto :usage
if not defined SIZE set "SIZE=640x360"
if not defined FRAMES set "FRAMES=10"
if not defined CONFIG set "CONFIG=Debug"
set "CFG="
if /i "%CONFIG%"=="Debug"   (set "CONFIG=Debug"   & set "CFG=debug")
if /i "%CONFIG%"=="Release" (set "CONFIG=Release" & set "CFG=release")
if not defined CFG (
    echo [gputest_android] config must be Debug or Release: %CONFIG%
    set "RC=1" & goto :finish
)
rem From tests\suite.tsv (_suite_tol.bat android): the android_tol / android_allow
rem flags where the S23 measured apart from windows vulkan, else tol / allow.
set "DTOL_SET="
if defined YR_GPUTEST_DEPTH_TOL set "DTOL_SET=1"
call "%~dp0_suite_tol.bat" %BLOCK% android
if not defined DTOL_SET if "%YR_GPUTEST_DEPTH_TOL%"=="0" set "YR_GPUTEST_DEPTH_TOL=0.000001"
rem No suite row: the defaults (83b291ca had left a stray line here, so TOL was empty).
if not defined YR_GPUTEST_TOL set "YR_GPUTEST_TOL=0"
if not defined YR_GPUTEST_DEPTH_TOL set "YR_GPUTEST_DEPTH_TOL=0.000001"
if not defined YR_GPUTEST_ALLOW set "YR_GPUTEST_ALLOW=0"
if not defined YR_GPUTEST_TIMEOUT set "YR_GPUTEST_TIMEOUT=120"

where adb >nul 2>&1 || (echo [gputest_android] adb not found in PATH. & set "RC=1" & goto :finish)

if not defined YR_GPUTEST_APP set "YR_GPUTEST_APP=gputest"
set "APPID=%YR_GPUTEST_APP:_=%"
set "PKG=onart.yermplus.%APPID%"
set "DEV=/sdcard/Android/data/%PKG%/files/gputest"
set "CMP=%YR_ROOT%\build\tools\yr_imgcmp\bin\yr_imgcmp.exe"
set "OUT=%YR_ROOT%\build\gputest\%BLOCK%_%SIZE%_android"
set "REF=%YR_ROOT%\build\gputest\%BLOCK%_%SIZE%\run1"

if not exist "%CMP%" (
    if defined YR_VCVARS call "%YR_VCVARS%" >nul
    set "TOOL_GEN="
    where ninja >nul 2>&1
    if not errorlevel 1 set "TOOL_GEN=-G Ninja"
    if not exist "%YR_ROOT%\build\tools\yr_imgcmp\CMakeCache.txt" cmake -S "%YR_ROOT%\tools\yr_imgcmp" -B "%YR_ROOT%\build\tools\yr_imgcmp" !TOOL_GEN!
    cmake --build "%YR_ROOT%\build\tools\yr_imgcmp" --config Release
    if not exist "%CMP%" (
        echo [gputest_android] could not build yr_imgcmp
        set "RC=1" & goto :finish
    )
)

rem GPU test mutual exclusion (spec-04p G8f, spec-23 TR): the app on the device
rem does not lock, so the rest of this script runs under yr_gpulock holding the
rem device's own exclusive lock yerm_gpu_android_<serial> (":" becomes "_"; the
rem desktop GPU lock is not taken). YR_GPUTEST_LOCK_ARGS is passed to it
rem (--lock-timeout N, default 600 / --no-wait).
if not "%YR_GPULOCK_HELD%"=="1" (
    set "SERIAL=%ANDROID_SERIAL%"
    if not defined SERIAL for /f "delims=" %%s in ('adb get-serialno 2^>nul') do set "SERIAL=%%s"
    if not defined SERIAL (echo [gputest_android] no device ^(adb get-serialno^) & set "RC=1" & goto :finish)
    set "SERIAL=!SERIAL::=_!"
    set "LOCK=%YR_ROOT%\build\tools\yr_gpulock\bin\yr_gpulock.exe"
    if not exist "!LOCK!" (
        if defined YR_VCVARS call "%YR_VCVARS%" >nul
        set "TOOL_GEN="
        where ninja >nul 2>&1
        if not errorlevel 1 set "TOOL_GEN=-G Ninja"
        if not exist "%YR_ROOT%\build\tools\yr_gpulock\CMakeCache.txt" cmake -S "%YR_ROOT%\tools\yr_gpulock" -B "%YR_ROOT%\build\tools\yr_gpulock" !TOOL_GEN!
        cmake --build "%YR_ROOT%\build\tools\yr_gpulock" --config Release
        if not exist "!LOCK!" (
            echo [gputest_android] could not build yr_gpulock
            set "RC=1" & goto :finish
        )
    )
    "!LOCK!" --lock-name yerm_gpu_android_!SERIAL! %YR_GPUTEST_LOCK_ARGS% -- "%~f0" %*
    set "RC=!errorlevel!"
    goto :finish
)

if exist "%OUT%" rmdir /s /q "%OUT%"
mkdir "%OUT%\run1" "%OUT%\run2"
set "FAILS=0"

set "EXTRA="
rem for /f splits on spaces only (a plain for would also split NAME=VALUE at "=").
set "ENVREST=%YR_GPUTEST_ENV%"
:env_loop
if not defined ENVREST goto :env_done
for /f "tokens=1* delims= " %%a in ("!ENVREST!") do (
    set "EXTRA=!EXTRA! --env %%a"
    set "ENVREST=%%b"
)
goto :env_loop
:env_done
echo ---------------------------------------------------------------- %BLOCK% %SIZE% frames %FRAMES% [%CONFIG%]!EXTRA!
for %%b in (vulkan gles3) do (
    set "APK=%YR_ROOT%\android\app\build-%APPID%\outputs\apk\%%b\%CFG%\app-%%b-%CFG%.apk"
    if not exist "!APK!" (
        echo [gputest_android] not built: !APK!
        set /a FAILS+=1
    ) else (
        adb install -r "!APK!" >nul
        if errorlevel 1 (
            echo [gputest_android] %%b install failed
            set /a FAILS+=1
        ) else (
            for %%r in (run1 run2) do call :run_once %%b %%r
        )
    )
)
del /q "%OUT%\run1\gputest_exit.txt" "%OUT%\run2\gputest_exit.txt" >nul 2>&1

echo ---------------------------------------------------------------- determinism (run2 vs run1, exact)
for %%f in ("%OUT%\run1\*.yrimg") do (
    set "LINE="
    for /f "delims=" %%l in ('""%CMP%" "%%f" "%OUT%\run2\%%~nxf" --show 0"') do if not defined LINE set "LINE=%%l"
    "%CMP%" "%%f" "%OUT%\run2\%%~nxf" --show 0 >nul 2>&1
    if errorlevel 1 set /a FAILS+=1
    echo %%~nf: !LINE!
)

if not exist "%REF%\%BLOCK%_vulkan_*.yrimg" (
    echo ---------------------------------------------------------------- no Windows vulkan result in %REF% ^(run gputest.bat first^), skipped
    goto :summary
)
echo ---------------------------------------------------------------- android vs windows vulkan (tol %YR_GPUTEST_TOL%, depth %YR_GPUTEST_DEPTH_TOL%, allow %YR_GPUTEST_ALLOW%)
rem File names carry backendName(): android Vulkan is "vulkan" like the PC, GLES3 is "opengles3".
for %%f in ("%REF%\%BLOCK%_vulkan_*.yrimg") do (
    set "NAME=%%~nxf"
    for %%b in (vulkan opengles3) do (
        set "OTHER=!NAME:_vulkan_=_%%b_!"
        set "T=%YR_GPUTEST_TOL%"
        echo !NAME! | findstr /c:"_depth" >nul && set "T=%YR_GPUTEST_DEPTH_TOL%"
        if not exist "%OUT%\run1\!OTHER!" (
            echo !OTHER!: missing
            set /a FAILS+=1
        ) else (
            "%CMP%" "%%f" "%OUT%\run1\!OTHER!" --tol !T! --allow %YR_GPUTEST_ALLOW% --show 3 --diff "%OUT%\diff_%%b_!OTHER:.yrimg=.png!" > "%OUT%\cmp.txt" 2>&1
            if errorlevel 1 set /a FAILS+=1
            set "FIRST=1"
            for /f "delims=" %%l in (%OUT%\cmp.txt) do (
                if defined FIRST (echo android !OTHER!: %%l) else (echo %%l)
                set "FIRST="
            )
        )
    )
)
if exist "%OUT%\cmp.txt" del "%OUT%\cmp.txt"

:summary
echo ----------------------------------------------------------------
if "%FAILS%"=="0" (
    echo [gputest_android] %BLOCK% %SIZE%: OK
    set "RC=0"
) else (
    echo [gputest_android] %BLOCK% %SIZE%: %FAILS% failure^(s^)
    set "RC=1"
)
goto :finish

rem ------------------------------------------------------------------
rem %1 = backend (vulkan, gles3), %2 = run1 or run2
:run_once
adb shell "rm -rf %DEV%" >nul 2>&1
adb logcat -c >nul 2>&1
adb shell "am start -S -W -n %PKG%/onart.yermplus.MainActivity --es yr_args '--block %BLOCK% --size %SIZE% --frames %FRAMES%!EXTRA!'" >nul
set "CODE="
set /a T=0
:wait_exit
for /f "delims=" %%c in ('adb shell "cat %DEV%/gputest_exit.txt 2>/dev/null"') do if not defined CODE set "CODE=%%c"
if defined CODE goto :got_exit
set /a T+=1
if !T! geq %YR_GPUTEST_TIMEOUT% goto :got_exit
rem timeout fails at once when stdin is not a console (the loop then spins); ping waits ~1s anywhere.
ping -n 2 127.0.0.1 >nul
goto :wait_exit
:got_exit
if not defined CODE (
    echo %1 %2: timed out after %YR_GPUTEST_TIMEOUT%s - app died? see adb logcat -s yerm
    set /a FAILS+=1
) else (
    for /f "skip=1 delims=" %%l in ('adb shell "cat %DEV%/gputest_exit.txt"') do echo %2 %%l
    adb pull "%DEV%/." "%OUT%\%2" >nul
    if errorlevel 1 (
        echo [gputest_android] %1 %2 pull failed
        set /a FAILS+=1
    )
    adb logcat -d -s yerm > "%OUT%\%2\logcat_%1.txt" 2>nul
    if not "!CODE!"=="0" (
        echo [gputest_android] %1 %2 exited !CODE!
        set /a FAILS+=1
    )
)
adb shell "am force-stop %PKG%" >nul 2>&1
goto :eof

:usage
echo.
echo   gputest_android.bat ^<block^> [WxH] [frames] [Debug^|Release]
echo.
echo   Installs android\app\build-gputest\outputs\apk\^<vulkan^|gles3^>\^<cfg^>\*.apk
echo   and runs it twice per backend through adb.
echo.
set "RC=1"

:finish
chcp %YR_CP% >nul
endlocal & exit /b %RC%
