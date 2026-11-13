@echo off
rem Tool capture test (spec-17 T1): run ouroboros --capture for every layout in
rem tests\tool\layouts on every tool backend (vulkan, d3d11, d3d12), twice, and
rem compare the images. Does not build; build first:
rem   cmake --build build\windows-debug --target ouroboros_vulkan ouroboros_d3d11 ouroboros_d3d12
rem
rem   capture.bat [WxH] [Debug|Release]
rem
rem Output: build\toolcapture\<WxH>\run1, run2 (<layout>_<backend>.yrimg/.png,
rem logs) and diff_*.png.
rem Checks: every run exits 0 (the tool's own pixel checks pass), run2 equals
rem run1 (determinism, exact), and each backend's run1 matches vulkan's run1
rem within YR_TOOL_TOL (default 0) per 8-bit channel, YR_TOOL_ALLOW pixels.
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
set "VK_LOADER_LAYERS_DISABLE=~implicit~"
set "OUT=%ROOT%\build\toolcapture\%SIZE%"
if exist "%OUT%" rmdir /s /q "%OUT%"
mkdir "%OUT%\run1" "%OUT%\run2"
set "FAIL=0"

for %%L in ("%~dp0layouts\*.json") do (
    set "LAY=%%~nL"
    for %%B in (vulkan d3d11 d3d12) do (
        for %%R in (run1 run2) do (
            "%LOCK%" -- "%BIN%\ouroboros_%%B.exe" --settings "%%~fL" --size %SIZE% --capture "%OUT%\%%R\!LAY!_%%B" > "%OUT%\%%R\!LAY!_%%B.log" 2>&1
            if errorlevel 1 (
                echo [toolcapture] FAIL !LAY! %%B %%R exit !errorlevel! ^(see %OUT%\%%R\!LAY!_%%B.log^)
                set "FAIL=1"
            ) else (
                echo [toolcapture] ok   !LAY! %%B %%R
            )
        )
        "%CMP%" "%OUT%\run1\!LAY!_%%B.yrimg" "%OUT%\run2\!LAY!_%%B.yrimg" --diff "%OUT%\diff_det_!LAY!_%%B.png"
        if errorlevel 1 (
            echo [toolcapture] FAIL determinism !LAY! %%B
            set "FAIL=1"
        )
        if not "%%B"=="vulkan" (
            "%CMP%" "%OUT%\run1\!LAY!_vulkan.yrimg" "%OUT%\run1\!LAY!_%%B.yrimg" --tol %YR_TOOL_TOL% --allow %YR_TOOL_ALLOW% --diff "%OUT%\diff_vk_!LAY!_%%B.png"
            if errorlevel 1 (
                echo [toolcapture] FAIL vulkan vs %%B !LAY!
                set "FAIL=1"
            )
        )
    )
)
if "%FAIL%"=="0" (echo [toolcapture] ALL OK) else (echo [toolcapture] FAILED)
exit /b %FAIL%
