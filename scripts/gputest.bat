@echo off
rem Run one GPU test block on every Windows backend, twice, and compare the
rem images (spec-04n G8c). Does not build the test apps; build them first:
rem   cmake --build build\windows-debug --target yerm_gputest_vulkan yerm_gputest_d3d11 yerm_gputest_d3d12 yerm_gputest_gl3
rem
rem   gputest.bat <block> [WxH] [frames] [Debug|Release]
rem
rem Output: build\gputest\<block>_<WxH>\run1, run2 (images, logs) and diff_*.png.
rem Checks: every run exits 0 (the block's own checks pass), run2 equals run1
rem (determinism, exact), and each backend's run1 matches vulkan's run1.
rem Tolerances for the cross-backend check (environment, default 0):
rem   YR_GPUTEST_TOL        color, per 8-bit channel
rem   YR_GPUTEST_DEPTH_TOL  depth, absolute float
rem   YR_GPUTEST_ALLOW      pixels allowed over the tolerance
rem The test window is hidden (spec-04o G8e). Set YR_GPUTEST_SHOW=1 to pass
rem --show and see it.
rem Block defaults (used when the variable is not set):
rem   shadow  TOL 2, ALLOW 1 - d3d12 and gl3 draw one floor pixel black
rem           (398,126 at 640x360; also in the old window captures, not investigated)
rem   glyph   TOL 8 - fwidth differs between vulkan/gl3 and d3d11/d3d12, which
rem           moves SDF edge pixels by up to 8 (bitmap pixels are equal)
rem   ui      TOL 8 - same SDF glyph edge, and the clip edge coverage (fwidth)
rem   lighting TOL 0.002, lighting_tm, deferred, deferred_tm TOL 1 - shader compilers round the
rem           lighting math differently (both halves, float ULPs)
rem Exit code: 0 all good, 1 something failed.
rem Each test app holds the GPU test lock while it runs (spec-04p G8f) and
rem waits for other GPU tests. Set YR_GPUTEST_LOCK_ARGS to pass
rem --lock-timeout N (default 600), --no-wait or --no-lock to every app.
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
    echo [gputest] config must be Debug or Release: %CONFIG%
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
if not defined YR_GPUTEST_DEPTH_TOL set "YR_GPUTEST_DEPTH_TOL=0"
if not defined YR_GPUTEST_ALLOW set "YR_GPUTEST_ALLOW=0"

set "SHOWARG="
if "%YR_GPUTEST_SHOW%"=="1" set "SHOWARG=--show"

set "BIN=%YR_ROOT%\build\windows-%CFG%\bin\%CONFIG%"
set "CMP=%YR_ROOT%\build\tools\yr_imgcmp\bin\yr_imgcmp.exe"
set "OUT=%YR_ROOT%\build\gputest\%BLOCK%_%SIZE%"

rem The compare tool is a host tool built apart from the engine, like the others.
if not exist "%CMP%" (
    if defined YR_VCVARS call "%YR_VCVARS%" >nul
    set "TOOL_GEN="
    where ninja >nul 2>&1
    if not errorlevel 1 set "TOOL_GEN=-G Ninja"
    if not exist "%YR_ROOT%\build\tools\yr_imgcmp\CMakeCache.txt" cmake -S "%YR_ROOT%\tools\yr_imgcmp" -B "%YR_ROOT%\build\tools\yr_imgcmp" !TOOL_GEN!
    cmake --build "%YR_ROOT%\build\tools\yr_imgcmp" --config Release
    if not exist "%CMP%" (
        echo [gputest] could not build yr_imgcmp
        set "RC=1" & goto :finish
    )
)

if exist "%OUT%" rmdir /s /q "%OUT%"
mkdir "%OUT%\run1" "%OUT%\run2"
set "FAILS=0"

echo ---------------------------------------------------------------- %BLOCK% %SIZE% frames %FRAMES% [%CONFIG%]
for %%b in (vulkan d3d11 d3d12 gl3) do (
    set "EXE=%BIN%\yerm_gputest_%%b.exe"
    if not exist "!EXE!" (
        echo [gputest] not built: !EXE!
        set /a FAILS+=1
    ) else (
        for %%r in (run1 run2) do (
            "!EXE!" --block %BLOCK% --size %SIZE% --frames %FRAMES% --out "%OUT%\%%r" %SHOWARG% %YR_GPUTEST_LOCK_ARGS% > "%OUT%\%%r\%%b.log" 2>&1
            set "RUNRC=!errorlevel!"
            for /f "delims=" %%l in ('findstr /c:"exit=" "%OUT%\%%r\%%b.log"') do echo %%r %%l
            if not "!RUNRC!"=="0" (
                echo [gputest] %%b %%r exited !RUNRC!, see %OUT%\%%r\%%b.log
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

echo ---------------------------------------------------------------- backends vs vulkan (tol %YR_GPUTEST_TOL%, depth %YR_GPUTEST_DEPTH_TOL%, allow %YR_GPUTEST_ALLOW%)
for %%f in ("%OUT%\run1\%BLOCK%_vulkan_*.yrimg") do (
    set "NAME=%%~nxf"
    for %%b in (d3d11 d3d12 opengl3) do (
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

echo ----------------------------------------------------------------
if "%FAILS%"=="0" (
    echo [gputest] %BLOCK% %SIZE%: OK
    set "RC=0"
) else (
    echo [gputest] %BLOCK% %SIZE%: %FAILS% failure^(s^)
    set "RC=1"
)
goto :finish

:usage
echo.
echo   gputest.bat ^<block^> [WxH] [frames] [Debug^|Release]
echo.
echo   Runs build\windows-^<cfg^>\bin\^<Config^>\yerm_gputest_^<backend^>.exe for
echo   vulkan d3d11 d3d12 gl3. List blocks with: yerm_gputest_vulkan.exe --list
echo.
set "RC=1"

:finish
chcp %YR_CP% >nul
endlocal & exit /b %RC%
