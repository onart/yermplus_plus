@echo off
rem Build one target.
rem   build.bat <target> [Debug|Release]
rem
rem NOTE: keep this file pure ASCII. The chcp below switches the console to
rem UTF-8 so that cmake/gradle output is readable, but cmd loses its place in
rem a batch file that mixes a codepage change with multi-byte characters.
rem Korean docs live in README.md.

setlocal

rem Remember the console codepage so it can be put back on exit. This must
rem sit inside setlocal, otherwise a nested build.bat overwrites the value
rem its caller saved.
for /f "tokens=2 delims=:" %%c in ('chcp') do set "YR_CP=%%c"
chcp 65001 >nul

call "%~dp0_env.bat"
call "%~dp0_targets.bat"

rem Double-clicking from Explorer makes scripts\ the working directory, but
rem "cmake --preset" looks for CMakePresets.json in the working directory.
pushd "%YR_ROOT%"

set "TARGET=%~1"
set "CONFIG=%~2"
if not defined CONFIG set "CONFIG=Debug"

rem Preset names are lowercase.
set "CFG="
if /i "%CONFIG%"=="Debug"   (set "CONFIG=Debug"   & set "CFG=debug")
if /i "%CONFIG%"=="Release" (set "CONFIG=Release" & set "CFG=release")
if not defined CFG (
    echo [build] config must be Debug or Release: %CONFIG%
    set "RC=1" ^& goto :finish
)

if not defined TARGET goto :usage
if /i "%TARGET%"=="-h"     goto :usage
if /i "%TARGET%"=="--help" goto :usage

rem No platform prefix means windows.  (build.bat vulkan == build.bat win-vulkan)
echo %TARGET% | findstr /b /c:"win-" /c:"web-" /c:"android-" >nul || set "TARGET=win-%TARGET%"

echo %YR_TARGETS_ALL% | findstr /c:"%TARGET%" >nul
if errorlevel 1 (
    echo [build] unknown target: %TARGET%
    goto :usage
)

rem The shader tool (tools/yr_shaderc) is a host executable built apart from
rem the engine. Every target bakes shaders with it, so build it first; it is
rem quick when nothing changed. The font tool (tools/yr_fontbake) is the same
rem kind of host tool (cmake/YrFonts.cmake looks for it), and so is the asset
rem pack tool (tools/yr_pack, cmake/YrPacks.cmake), and the KTX2 tool (tools/ktx:
rem downloads KTX-Software once and builds its ktx tool, cmake/YrTextures.cmake),
rem and the glTF import tool (tools/yr_gltf, calls ktx for textures), and the
rem baked-script generator (tools/yr_scripting, cmake/YrScripting.cmake, spec-37).
call :build_tool yr_shaderc
if errorlevel 1 (set "RC=1" & goto :finish)
call :build_tool yr_fontbake
if errorlevel 1 (set "RC=1" & goto :finish)
call :build_tool yr_pack
if errorlevel 1 (set "RC=1" & goto :finish)
call :build_tool ktx
if errorlevel 1 (set "RC=1" & goto :finish)
call :build_tool yr_gltf
if errorlevel 1 (set "RC=1" & goto :finish)
call :build_tool yr_scripting
if errorlevel 1 (set "RC=1" & goto :finish)

if /i "%TARGET:~0,4%"=="win-"     goto :build_win
if /i "%TARGET:~0,4%"=="web-"     goto :build_web
if /i "%TARGET:~0,8%"=="android-" goto :build_android
goto :usage

rem ------------------------------------------------------------------ windows
:build_win
set "BACKEND=%TARGET:win-=%"
rem Makefile/Ninja style generators need the compiler on PATH; the Visual
rem Studio generator does not. Best effort either way - if neither applies,
rem CMake reports it far more precisely than this script could.
if defined YR_VCVARS (
    echo [build] compiler env: %YR_VCVARS%
    call "%YR_VCVARS%" >nul
)
rem The presets leave the generator open. When this script configures, it
rem picks Ninja if it is on PATH (vcvars puts the one shipped with Visual
rem Studio there): it builds in parallel, unlike the NMake default. Without
rem Ninja, or when CMAKE_GENERATOR is set, CMake's own choice stands. An
rem existing build folder keeps the generator it was configured with.
set "WIN_GEN="
if not defined CMAKE_GENERATOR (
    where ninja >nul 2>&1
    if not errorlevel 1 set "WIN_GEN=-G Ninja"
)
if not exist "%YR_ROOT%\build\windows-%CFG%\CMakeCache.txt" (
    cmake --preset windows-%CFG% %WIN_GEN% || (set "RC=1" & goto :finish)
)
call :check_deps "%YR_ROOT%\build\windows-%CFG%" || (set "RC=1" & goto :finish)
cmake --build "%YR_ROOT%\build\windows-%CFG%" --config %CONFIG% --target yerm_%BACKEND% || (set "RC=1" & goto :finish)
echo [build] OK  %YR_ROOT%\build\windows-%CFG%\bin\%CONFIG%\yerm_%BACKEND%.exe
set "RC=0" & goto :finish

rem ------------------------------------------------------------------ web
:build_web
set "BACKEND=%TARGET:web-=%"
if not defined YR_EMSDK (
    echo [build] emsdk not found. Set the EMSDK variable, or run emsdk_env first.
    set "RC=1" & goto :finish
)
set "EMSDK=%YR_EMSDK%"
echo [build] emsdk: %EMSDK%
if not exist "%YR_ROOT%\build\web-%CFG%\CMakeCache.txt" (
    cmake --preset web-%CFG% || (set "RC=1" & goto :finish)
)
cmake --build "%YR_ROOT%\build\web-%CFG%" --config %CONFIG% --target yerm_%BACKEND% || (set "RC=1" & goto :finish)
echo [build] OK  %YR_ROOT%\build\web-%CFG%\bin\%CONFIG%\yerm_%BACKEND%.html
set "RC=0" & goto :finish

rem ------------------------------------------------------------------ android
:build_android
set "BACKEND=%TARGET:android-=%"
if /i "%BACKEND%"=="vulkan" set "FLAVOR=Vulkan"
if /i "%BACKEND%"=="gles3"  set "FLAVOR=Gles3"
if not defined YR_JDK (
    echo [build] JDK 17 not found. Set JAVA_HOME.
    set "RC=1" & goto :finish
)
set "JAVA_HOME=%YR_JDK%"
echo [build] jdk: %JAVA_HOME%
rem Call by absolute path: the current directory may be excluded from the search path.
call "%YR_ROOT%\android\gradlew.bat" -p "%YR_ROOT%\android" assemble%FLAVOR%%CONFIG% --console=plain
if errorlevel 1 (set "RC=1" & goto :finish)
echo [build] OK  %YR_ROOT%\android\app\build\outputs\apk\%BACKEND%
set "RC=0" & goto :finish

rem ------------------------------------------------------------------ host tools
rem %1 = tool folder under tools\ (yr_shaderc, yr_fontbake)
:build_tool
setlocal
set "TOOL_BUILD=%YR_ROOT%\build\tools\%~1"
if defined YR_VCVARS call "%YR_VCVARS%" >nul
if exist "%TOOL_BUILD%\CMakeCache.txt" goto :tool_configured
set "TOOL_GEN="
where ninja >nul 2>&1
if not errorlevel 1 set "TOOL_GEN=-G Ninja"
cmake -S "%YR_ROOT%\tools\%~1" -B "%TOOL_BUILD%" %TOOL_GEN%
if errorlevel 1 (endlocal & exit /b 1)
:tool_configured
call :check_deps "%TOOL_BUILD%"
if errorlevel 1 (endlocal & exit /b 1)
cmake --build "%TOOL_BUILD%" --config Release
if errorlevel 1 (endlocal & exit /b 1)
endlocal & exit /b 0

rem ------------------------------------------------------------------ header deps check
rem %1 = build folder. Stops when the /showIncludes prefix in its rules.ninja
rem differs from what cl prints in this console: ninja would then record no
rem header dependencies at all and skip rebuilding objects after a header
rem change. It never reconfigures by itself; the message says how to.
rem Folders that are not configured yet, or not MSVC + Ninja, pass.
:check_deps
cmake -DYR_DIR="%~1" -P "%YR_ROOT%\cmake\YrMsvcDeps.cmake"
exit /b %errorlevel%

rem ------------------------------------------------------------------
:usage
echo.
echo   build.bat ^<target^> [Debug^|Release]
echo.
echo   windows : %YR_TARGETS_WIN%
echo   web     : %YR_TARGETS_WEB%
echo   android : %YR_TARGETS_ANDROID%
echo.
echo   The win- prefix may be omitted. Use build_all.bat to build everything.
echo.
set "RC=1"

:finish
popd
rem Pause only when launched by double-click, so the window does not vanish.
rem Running from an open console, or from build_all.bat, does not pause.
rem Set YR_NO_PAUSE to never pause.
if not defined YR_NO_PAUSE echo %CMDCMDLINE% | find /i "%~nx0" >nul && (echo.& pause)
if defined YR_CP chcp %YR_CP% >nul
exit /b %RC%
