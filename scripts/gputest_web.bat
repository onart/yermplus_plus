@echo off
rem Run one GPU test block on WebGL2 and WebGPU, twice each, and compare the
rem images (spec-04n G8d). Does not build the test pages; build them first:
rem   cmake --build build\web-debug --target yerm_gputest_webgl yerm_gputest_webgpu
rem
rem   gputest_web.bat <block> [WxH] [frames] [Debug|Release]
rem
rem Each run starts scripts\gputest_server.py, which serves the page, opens it
rem in the default browser and receives the images by POST. Keep the tab in
rem front: browsers stop requestAnimationFrame in hidden tabs.
rem Set YR_GPUTEST_NO_OPEN=1 to only print the address and wait.
rem
rem Output: build\gputest\<block>_<WxH>_web\run1, run2 and diff_*.png.
rem Checks: every run exits 0, run2 equals run1 (exact), and when
rem build\gputest\<block>_<WxH>\run1 holds a Windows vulkan result (gputest.bat),
rem each web image matches it.
rem Tolerances for that check (environment): YR_GPUTEST_TOL (color, default 0),
rem YR_GPUTEST_DEPTH_TOL (depth, default 0.000001 - WebGL stores depth as
rem z_ndc = 2d - 1, which moves D24 values by one step), YR_GPUTEST_ALLOW
rem (pixels over the tolerance, default 0). Block defaults: shadow TOL 2,
rem ALLOW 1 (webgpu on Windows runs on D3D12 and draws the same black pixel);
rem glyph TOL 8 (fwidth moves SDF edge pixels; on Windows both web backends
rem match d3d11/d3d12, not vulkan); ui TOL 8 (same SDF edge); lighting TOL 0.002, lighting_tm, deferred,
rem deferred_tm TOL 1
rem (shader compilers round the lighting math differently).
rem Exit code: 0 all good, 1 something failed.
rem The whole run holds the GPU test lock (spec-04p G8f) through
rem build\tools\yr_gpulock (built when missing). Set YR_GPUTEST_LOCK_ARGS to
rem pass --lock-timeout N (default 600), --no-wait or --no-lock to it.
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
    echo [gputest_web] config must be Debug or Release: %CONFIG%
    set "RC=1" & goto :finish
)
if /i "%BLOCK%"=="shadow" (
    if not defined YR_GPUTEST_TOL set "YR_GPUTEST_TOL=2"
    if not defined YR_GPUTEST_ALLOW set "YR_GPUTEST_ALLOW=1"
)
if /i "%BLOCK%"=="glyph" (
    if not defined YR_GPUTEST_TOL set "YR_GPUTEST_TOL=8"
)
if /i "%BLOCK%"=="ui" (
    if not defined YR_GPUTEST_TOL set "YR_GPUTEST_TOL=8"
)
if /i "%BLOCK%"=="lighting" (
    if not defined YR_GPUTEST_TOL set "YR_GPUTEST_TOL=0.002"
)
if /i "%BLOCK%"=="lighting_tm" (
    if not defined YR_GPUTEST_TOL set "YR_GPUTEST_TOL=1"
)
if /i "%BLOCK%"=="deferred" (
    if not defined YR_GPUTEST_TOL set "YR_GPUTEST_TOL=1"
)
if /i "%BLOCK%"=="deferred_tm" (
    if not defined YR_GPUTEST_TOL set "YR_GPUTEST_TOL=1"
)
if not defined YR_GPUTEST_TOL set "YR_GPUTEST_TOL=0"
if not defined YR_GPUTEST_DEPTH_TOL set "YR_GPUTEST_DEPTH_TOL=0.000001"
if not defined YR_GPUTEST_ALLOW set "YR_GPUTEST_ALLOW=0"
if not defined YR_GPUTEST_PORT set "YR_GPUTEST_PORT=8792"
set "OPEN=--open"
if defined YR_GPUTEST_NO_OPEN set "OPEN="

where python >nul 2>&1 || (echo [gputest_web] python is required. & set "RC=1" & goto :finish)

set "BIN=%YR_ROOT%\build\web-%CFG%\bin\%CONFIG%"
set "CMP=%YR_ROOT%\build\tools\yr_imgcmp\bin\yr_imgcmp.exe"
set "OUT=%YR_ROOT%\build\gputest\%BLOCK%_%SIZE%_web"
set "REF=%YR_ROOT%\build\gputest\%BLOCK%_%SIZE%\run1"

if not exist "%CMP%" (
    if defined YR_VCVARS call "%YR_VCVARS%" >nul
    set "TOOL_GEN="
    where ninja >nul 2>&1
    if not errorlevel 1 set "TOOL_GEN=-G Ninja"
    if not exist "%YR_ROOT%\build\tools\yr_imgcmp\CMakeCache.txt" cmake -S "%YR_ROOT%\tools\yr_imgcmp" -B "%YR_ROOT%\build\tools\yr_imgcmp" !TOOL_GEN!
    cmake --build "%YR_ROOT%\build\tools\yr_imgcmp" --config Release
    if not exist "%CMP%" (
        echo [gputest_web] could not build yr_imgcmp
        set "RC=1" & goto :finish
    )
)

rem GPU test mutual exclusion (spec-04p G8f): the app on the device does not
rem lock, so the rest of this script runs under yr_gpulock, which holds the same
rem lock as the desktop test apps (yerm_gpu_test). YR_GPUTEST_LOCK_ARGS is passed
rem to it (--lock-timeout N, default 600 / --no-wait / --no-lock).
if not "%YR_GPULOCK_HELD%"=="1" (
    set "LOCK=%YR_ROOT%\build\tools\yr_gpulock\bin\yr_gpulock.exe"
    if not exist "!LOCK!" (
        if defined YR_VCVARS call "%YR_VCVARS%" >nul
        set "TOOL_GEN="
        where ninja >nul 2>&1
        if not errorlevel 1 set "TOOL_GEN=-G Ninja"
        if not exist "%YR_ROOT%\build\tools\yr_gpulock\CMakeCache.txt" cmake -S "%YR_ROOT%\tools\yr_gpulock" -B "%YR_ROOT%\build\tools\yr_gpulock" !TOOL_GEN!
        cmake --build "%YR_ROOT%\build\tools\yr_gpulock" --config Release
        if not exist "!LOCK!" (
            echo [gputest_web] could not build yr_gpulock
            set "RC=1" & goto :finish
        )
    )
    "!LOCK!" %YR_GPUTEST_LOCK_ARGS% -- "%~f0" %*
    set "RC=!errorlevel!"
    goto :finish
)

if exist "%OUT%" rmdir /s /q "%OUT%"
mkdir "%OUT%\run1" "%OUT%\run2"
set "FAILS=0"

echo ---------------------------------------------------------------- %BLOCK% %SIZE% frames %FRAMES% [%CONFIG%]
for %%b in (webgl webgpu) do (
    if not exist "%BIN%\yerm_gputest_%%b.html" (
        echo [gputest_web] not built: %BIN%\yerm_gputest_%%b.html
        set /a FAILS+=1
    ) else (
        for %%r in (run1 run2) do (
            echo %%b %%r
            python "%~dp0gputest_server.py" --root "%BIN%" --page yerm_gputest_%%b.html --args "--block %BLOCK% --size %SIZE% --frames %FRAMES%" --out "%OUT%\%%r" --port %YR_GPUTEST_PORT% %OPEN%
            if errorlevel 1 (
                echo [gputest_web] %%b %%r failed
                set /a FAILS+=1
            )
        )
    )
)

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
echo ---------------------------------------------------------------- web vs windows vulkan (tol %YR_GPUTEST_TOL%, depth %YR_GPUTEST_DEPTH_TOL%, allow %YR_GPUTEST_ALLOW%)
for %%f in ("%REF%\%BLOCK%_vulkan_*.yrimg") do (
    set "NAME=%%~nxf"
    for %%b in (webgl webgpu) do (
        set "OTHER=!NAME:_vulkan_=_%%b_!"
        set "T=%YR_GPUTEST_TOL%"
        echo !NAME! | findstr /c:"_depth" >nul && set "T=%YR_GPUTEST_DEPTH_TOL%"
        if not exist "%OUT%\run1\!OTHER!" (
            echo !OTHER!: missing
            set /a FAILS+=1
        ) else (
            "%CMP%" "%%f" "%OUT%\run1\!OTHER!" --tol !T! --allow %YR_GPUTEST_ALLOW% --show 3 --diff "%OUT%\diff_!OTHER:.yrimg=.png!" > "%OUT%\cmp.txt" 2>&1
            if errorlevel 1 set /a FAILS+=1
            set "FIRST=1"
            for /f "delims=" %%l in (%OUT%\cmp.txt) do (
                if defined FIRST (echo !OTHER!: %%l) else (echo %%l)
                set "FIRST="
            )
        )
    )
)
if exist "%OUT%\cmp.txt" del "%OUT%\cmp.txt"

:summary
echo ----------------------------------------------------------------
if "%FAILS%"=="0" (
    echo [gputest_web] %BLOCK% %SIZE%: OK
    set "RC=0"
) else (
    echo [gputest_web] %BLOCK% %SIZE%: %FAILS% failure^(s^)
    set "RC=1"
)
goto :finish

:usage
echo.
echo   gputest_web.bat ^<block^> [WxH] [frames] [Debug^|Release]
echo.
echo   Serves build\web-^<cfg^>\bin\^<Config^>\yerm_gputest_^<webgl^|webgpu^>.html
echo   and opens it in the default browser, two runs per backend.
echo.
set "RC=1"

:finish
chcp %YR_CP% >nul
endlocal & exit /b %RC%
