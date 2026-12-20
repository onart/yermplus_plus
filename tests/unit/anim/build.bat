@echo off
setlocal
rem 3D animation (spec-58 AN1 bake of skins/animations in src/scene/yr_gltf_import.cpp, AN2 clip/rig/player in src/scene/yr_anim_clip.cpp) CPU unit tests, no GPU.
rem Uses the Khronos samples in tests/gpu/models (RiggedSimple, CesiumMan, Fox). Calls MSVC directly, separate from the engine targets.
rem   build.bat           MSVC /O2 /MT, then run
rem   build.bat asan      MSVC /fsanitize=address, then run
rem   build.bat clang     clang-cl from the VS install, then run

set "ROOT=%~dp0..\..\.."
for %%I in ("%ROOT%") do set "ROOT=%%~fI"
set "MODE=%~1"
if "%MODE%"=="" set "MODE=release"
set "OUT=%ROOT%\build\unit\anim\%MODE%"
if not exist "%OUT%\" mkdir "%OUT%"

rem vcvars once: skip when the caller already ran it.
if defined VCToolsInstallDir goto :have_vc
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`call "%VSWHERE%" -latest -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul 2>nul || exit /b 1
:have_vc

set "FLAGS=/nologo /std:c++17 /utf-8 /W4 /permissive- /EHs-c- /D_HAS_EXCEPTIONS=0 /DYR_NO_LOG /D_CRT_SECURE_NO_WARNINGS /DYR_PLATFORM_WINDOWS /I"%ROOT%\src\core" /I"%ROOT%\externals""
set "CC=cl"
if "%MODE%"=="release" set "FLAGS=%FLAGS% /O2 /MT"
if "%MODE%"=="asan" set "FLAGS=%FLAGS% /O1 /MT /Zi /fsanitize=address"
if "%MODE%"=="clang" (
    set "CC=%VCToolsInstallDir%..\..\Llvm\x64\bin\clang-cl.exe"
    set "FLAGS=%FLAGS% /O2 /MT"
)
set "MO=%ROOT%\externals\meshoptimizer"
"%CC%" %FLAGS% /Fe:"%OUT%\test_anim.exe" /Fo:"%OUT%\\" /Fd:"%OUT%\\" "%~dp0test_anim.cpp" "%ROOT%\src\scene\yr_anim_clip.cpp" "%ROOT%\src\scene\yr_timeline.cpp" "%ROOT%\src\scene\yr_gltf_import.cpp" "%ROOT%\src\core\yr_model_asset.cpp" "%ROOT%\src\core\yr_array.cpp" "%ROOT%\src\core\yr_log.cpp" "%ROOT%\src\core\yr_published.cpp" "%ROOT%\src\core\yr_string.cpp" "%ROOT%\src\core\yr_map.cpp" "%ROOT%\externals\mikktspace\mikktspace.c" "%MO%\allocator.cpp" "%MO%\clusterizer.cpp" "%MO%\indexanalyzer.cpp" "%MO%\indexcodec.cpp" "%MO%\indexgenerator.cpp" "%MO%\meshletcodec.cpp" "%MO%\meshletutils.cpp" "%MO%\opacitymap.cpp" "%MO%\overdrawoptimizer.cpp" "%MO%\partition.cpp" "%MO%\quantization.cpp" "%MO%\rasterizer.cpp" "%MO%\remesher.cpp" "%MO%\simplifier.cpp" "%MO%\spatialorder.cpp" "%MO%\stripifier.cpp" "%MO%\tangentspace.cpp" "%MO%\vcacheoptimizer.cpp" "%MO%\vertexcodec.cpp" "%MO%\vertexfilter.cpp" "%MO%\vfetchoptimizer.cpp" || exit /b 1
"%OUT%\test_anim.exe" "%ROOT%"
exit /b %ERRORLEVEL%
