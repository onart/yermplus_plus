@echo off
rem Tool capture test (spec-17 T1, T2, T3): run ouroboros --capture for every layout in
rem tests\tool\layouts on every tool backend (vulkan, d3d11, d3d12), twice, and
rem compare the images. The layout "stage" instead runs the sample game tool
rem (ouroboros_sample_*) on tests\tool\sample_game with stages/demo.yrstage open
rem and the node "satellite" selected (tree, inspector, viewport drawing the stage
rem with the tool camera, grid, icons, selection outline and gizmo). The layout
rem "stagepick" opens the same stage and picks a viewport pixel (--pick, ID pass
rem readback); its log must name the picked node (pillarL).
rem Does not build; build first:
rem   cmake --build build\windows-debug --target ouroboros_vulkan ouroboros_d3d11 ouroboros_d3d12
rem   cmake --build build\windows-debug --target ouroboros_sample_vulkan ouroboros_sample_d3d11 ouroboros_sample_d3d12
rem
rem   capture.bat [WxH] [Debug|Release]
rem
rem Output: build\toolcapture\<WxH>\run1, run2 (<layout>_<backend>.yrimg/.png,
rem logs) and diff_*.png.
rem Checks: every run exits 0 (the tool's own pixel checks pass), run2 equals
rem run1 (determinism, exact), and each backend's run1 matches vulkan's run1
rem within YR_TOOL_TOL (default 0; the stage layout YR_TOOL_STAGE_TOL, default 1)
rem per 8-bit channel, YR_TOOL_ALLOW pixels.
rem Each run holds the GPU test lock (tools/yr_gpulock) because the tool does
rem not take it by itself.
rem Exit code: 0 all good, 1 something failed.
rem
rem NOTE: keep this file pure ASCII.

setlocal EnableDelayedExpansion
for %%i in ("%~dp0..\..") do set "ROOT=%%~fi"
set "SIZE=%~1"
if "%SIZE%"=="" set "SIZE=1280x720"
set "CONFIG=%~2"
if "%CONFIG%"=="" set "CONFIG=Debug"
set "BIN=%ROOT%\build\windows-debug\bin\%CONFIG%"
if /i "%CONFIG%"=="Release" set "BIN=%ROOT%\build\windows-release\bin\%CONFIG%"
set "LOCK=%ROOT%\build\tools\yr_gpulock\bin\yr_gpulock.exe"
set "CMP=%ROOT%\build\tools\yr_imgcmp\bin\yr_imgcmp.exe"
if not defined YR_TOOL_TOL set "YR_TOOL_TOL=0"
if not defined YR_TOOL_ALLOW set "YR_TOOL_ALLOW=0"
rem The stage layout draws a lit 3D scene: backends may round lighting by 1 (8-bit).
if not defined YR_TOOL_STAGE_TOL set "YR_TOOL_STAGE_TOL=1"
set "VK_LOADER_LAYERS_DISABLE=~implicit~"
rem Debug alerts: log and go on (no dialog box).
set "YR_TEST=1"
set "OUT=%ROOT%\build\toolcapture\%SIZE%"
if exist "%OUT%" rmdir /s /q "%OUT%"
mkdir "%OUT%\run1" "%OUT%\run2"
set "FAIL=0"

set "STAGE_ARGS=%~dp0sample_game --stage stages/demo.yrstage --select satellite"
rem stagepick: the tool camera's viewport pixel 507,73 (1280x720) is the cap of pillarL (embedded) -> picks pillarL (T3 P2).
set "PICK_ARGS=%~dp0sample_game --stage stages/demo.yrstage --pick 507,73"
for %%L in ("%~dp0layouts\*.json") do (
    set "LAY=%%~nL"
    set "EXE=ouroboros"
    set "EXTRA="
    set "TOL=%YR_TOOL_TOL%"
    if /i "%%~nL"=="stage" (
        set "EXE=ouroboros_sample"
        set "EXTRA=%STAGE_ARGS%"
        set "TOL=%YR_TOOL_STAGE_TOL%"
    )
    if /i "%%~nL"=="stagepick" (
        set "EXE=ouroboros_sample"
        set "EXTRA=%PICK_ARGS%"
        set "TOL=%YR_TOOL_STAGE_TOL%"
    )
    for %%B in (vulkan d3d11 d3d12) do (
        for %%R in (run1 run2) do (
            "%LOCK%" --lock-shared -- "%BIN%\!EXE!_%%B.exe" !EXTRA! --settings "%%~fL" --size %SIZE% --capture "%OUT%\%%R\!LAY!_%%B" > "%OUT%\%%R\!LAY!_%%B.log" 2>&1
            if errorlevel 1 (
                echo [toolcapture] FAIL !LAY! %%B %%R exit !errorlevel! ^(see %OUT%\%%R\!LAY!_%%B.log^)
                set "FAIL=1"
            ) else (
                echo [toolcapture] ok   !LAY! %%B %%R
            )
            if /i "!LAY!"=="stagepick" (
                findstr /c:"[tool] pick 507 73 -> pillarL" "%OUT%\%%R\!LAY!_%%B.log" >nul
                if errorlevel 1 (
                    echo [toolcapture] FAIL !LAY! %%B %%R pick did not select pillarL
                    set "FAIL=1"
                )
            )
        )
        "%CMP%" "%OUT%\run1\!LAY!_%%B.yrimg" "%OUT%\run2\!LAY!_%%B.yrimg" --diff "%OUT%\diff_det_!LAY!_%%B.png"
        if errorlevel 1 (
            echo [toolcapture] FAIL determinism !LAY! %%B
            set "FAIL=1"
        )
        if not "%%B"=="vulkan" (
            "%CMP%" "%OUT%\run1\!LAY!_vulkan.yrimg" "%OUT%\run1\!LAY!_%%B.yrimg" --tol !TOL! --allow %YR_TOOL_ALLOW% --diff "%OUT%\diff_vk_!LAY!_%%B.png"
            if errorlevel 1 (
                echo [toolcapture] FAIL vulkan vs %%B !LAY!
                set "FAIL=1"
            )
        )
    )
)
if "%FAIL%"=="0" (echo [toolcapture] ALL OK) else (echo [toolcapture] FAILED)
exit /b %FAIL%
