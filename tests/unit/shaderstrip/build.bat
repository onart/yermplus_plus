@echo off
setlocal enabledelayedexpansion
rem Shader blob stripping (spec-26) unit test: bake a fixture with yr_shaderc (all six targets), strip it per target with
rem yr_shaderc --strip, bake a pack with yr_pack and split it with yr_pack --split, then check the results in C++
rem (ShaderStrip, ShaderBlob, the pack tables, attachAssetPack with shader targets).
rem   build.bat           MSVC /O2, then run
rem   build.bat asan      MSVC /fsanitize=address, then run
rem Needs build\tools\yr_shaderc\bin\yr_shaderc.exe and build\tools\yr_pack\bin\yr_pack.exe (scripts\build.bat builds them).
rem Set YR_SHADERC / YR_PACK to use other tools (mutation copies).

set "ROOT=%~dp0..\..\.."
for %%I in ("%ROOT%") do set "ROOT=%%~fI"
set "MODE=%~1"
if "%MODE%"=="" set "MODE=release"
set "OUT=%ROOT%\build\unit\shaderstrip\%MODE%"
if not "%MUT_OUT%"=="" set "OUT=%MUT_OUT%"
if exist "%OUT%\" rmdir /s /q "%OUT%"
mkdir "%OUT%"
if "%YR_SHADERC%"=="" set "YR_SHADERC=%ROOT%\build\tools\yr_shaderc\bin\yr_shaderc.exe"
if "%YR_PACK%"=="" set "YR_PACK=%ROOT%\build\tools\yr_pack\bin\yr_pack.exe"

rem Bake the full container.
"%YR_SHADERC%" "%~dp0strip.vert" -o "%OUT%\full.yrsh" --targets spirv,glsl,essl,dxbc,dxil,wgsl > "%OUT%\bake.log" 2>&1
if errorlevel 1 (
    echo bake failed
    type "%OUT%\bake.log"
    exit /b 1
)
rem Strip per target with the tool (the test compares these with ShaderStrip in process).
for %%T in (spirv glsl essl dxbc dxil wgsl) do (
    "%YR_SHADERC%" --strip "%OUT%\full.yrsh" --targets %%T -o "%OUT%\%%T.yrsh" --header "%OUT%\%%T.h" --source "%OUT%\%%T.cpp" --symbol strip_%%T > "%OUT%\strip_%%T.log" 2>&1
    if errorlevel 1 (
        echo strip failed: %%T
        type "%OUT%\strip_%%T.log"
        exit /b 1
    )
)
rem These must be refused: broken input, empty target set.
set /a REFUSED=0
"%YR_SHADERC%" --strip "%~dp0strip.vert" --targets spirv -o "%OUT%\bad.yrsh" > "%OUT%\refuse1.log" 2>&1
if errorlevel 1 set /a REFUSED+=1
"%YR_SHADERC%" --strip "%OUT%\full.yrsh" --targets , -o "%OUT%\bad.yrsh" > "%OUT%\refuse2.log" 2>&1
if errorlevel 1 set /a REFUSED+=1

rem Pack: a mixed zstd region (shader + blob), a shader-only lz4 region, an uncompressed blob region.
> "%OUT%\a.txt" echo hello strip
copy /y "%~dp0strip.vert" "%OUT%\b.bin" >nul
(
    echo mix zstd SHADER s full.yrsh
    echo mix zstd BLOB a a.txt
    echo sh lz4 SHADER t spirv.yrsh
    echo raw none BLOB b b.bin
) > "%OUT%\w.list"
"%YR_PACK%" "%OUT%\w.list" -o "%OUT%\w.yrpack" > "%OUT%\pack.log" 2>&1 || (type "%OUT%\pack.log" & exit /b 1)
"%YR_PACK%" --split "%OUT%\w.yrpack" --backends vulkan,d3d12,gles3 -o "%OUT%\out\w.yrpack" > "%OUT%\split.log" 2>&1 || (type "%OUT%\split.log" & exit /b 1)
rem Refused: splitting a side pack again, an unknown backend.
"%YR_PACK%" --split "%OUT%\out\w.shaders.vulkan.yrpack" --backends vulkan -o "%OUT%\again.yrpack" > "%OUT%\refuse3.log" 2>&1
if errorlevel 1 set /a REFUSED+=1
"%YR_PACK%" --split "%OUT%\w.yrpack" --backends metal -o "%OUT%\again.yrpack" > "%OUT%\refuse4.log" 2>&1
if errorlevel 1 set /a REFUSED+=1
rem A pack without shaders stays as it is (byte copy when -o differs).
(
    echo raw none BLOB b b.bin
) > "%OUT%\plain.list"
"%YR_PACK%" "%OUT%\plain.list" -o "%OUT%\plain.yrpack" > "%OUT%\plain.log" 2>&1 || (type "%OUT%\plain.log" & exit /b 1)
"%YR_PACK%" --split "%OUT%\plain.yrpack" --backends vulkan -o "%OUT%\out\plain.yrpack" > "%OUT%\plain_split.log" 2>&1 || (type "%OUT%\plain_split.log" & exit /b 1)

rem vcvars once: skip when the caller already ran it (mutation runner).
if defined VCToolsInstallDir goto :have_vc
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`call "%VSWHERE%" -latest -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul 2>nul || exit /b 1
:have_vc

set "FLAGS=/nologo /std:c++17 /utf-8 /W4 /WX /permissive- /EHs-c- /D_HAS_EXCEPTIONS=0 /DNDEBUG /DYR_PLATFORM_WINDOWS /DYR_INTERNAL /D_CRT_SECURE_NO_WARNINGS /I"%ROOT%\externals""
set "CFLAGS=/nologo /W0 /DNDEBUG /DZSTD_DISABLE_ASM /DZSTD_LEGACY_SUPPORT=0 /I"%ROOT%\externals""
if "%MODE%"=="release" (
    set "FLAGS=%FLAGS% /O2 /MT"
    set "CFLAGS=%CFLAGS% /O2 /MT"
)
if "%MODE%"=="asan" (
    set "FLAGS=%FLAGS% /O1 /MT /Zi /fsanitize=address"
    set "CFLAGS=%CFLAGS% /O1 /MT /Zi /fsanitize=address"
)
mkdir "%OUT%\obj" "%OUT%\obj_c"
cl %CFLAGS% /MP /c /Fo:"%OUT%\obj_c\\" /Fd:"%OUT%\obj_c\\" "%ROOT%\externals\zstd\common\*.c" "%ROOT%\externals\zstd\decompress\*.c" "%ROOT%\externals\lz4\lz4.c" || exit /b 1
cl %FLAGS% /MP /Fe:"%OUT%\test_shaderstrip.exe" /Fo:"%OUT%\obj\\" /Fd:"%OUT%\obj\\" "%~dp0test_shaderstrip.cpp" "%ROOT%\src\shaders\yr_shader_strip.cpp" "%ROOT%\src\shaders\yr_shader_blob.cpp" "%ROOT%\src\platform\yr_file.cpp" "%ROOT%\src\platform\yr_file_std.cpp" "%ROOT%\src\core\yr_array.cpp" "%ROOT%\src\core\yr_string.cpp" "%ROOT%\src\core\yr_log.cpp" "%ROOT%\src\core\yr_published.cpp" "%ROOT%\src\core\yr_map.cpp" "%ROOT%\src\core\yr_mutex.cpp" "%OUT%\obj_c\*.obj" || exit /b 1
"%OUT%\test_shaderstrip.exe" "%OUT%" 4 %REFUSED%
exit /b %ERRORLEVEL%
