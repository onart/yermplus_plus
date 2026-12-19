@echo off
rem Locate toolchains and export them as variables. Other scripts call this.
rem Exports: YR_ROOT, YR_VCVARS, YR_EMSDK, YR_JDK
rem
rem NOTE: keep this file pure ASCII. Scripts switch the console codepage at
rem startup, and cmd loses its place in a batch file that mixes a codepage
rem change with multi-byte characters. Korean docs live in README.md.

for %%i in ("%~dp0..") do set "YR_ROOT=%%~fi"

rem English compiler messages. CMake records the /showIncludes prefix at
rem configure time as raw bytes; a localized prefix ("Note: including file:"
rem in Korean) changes bytes with the console codepage, and build.bat builds
rem after chcp 65001, so a folder configured in another codepage gets no
rem header dependencies at all. The English prefix is ASCII and never changes.
rem VSLANG only works when the VS English language pack is installed; without
rem it cl stays Korean, which is why build.bat (and testrec.py) also pin the
rem console to 65001 for both configure and build. The fix that does not rely
rem on the caller is cmake/YrMsvcDeps.cmake: configure writes the prefix as
rem 65001 bytes and puts the cmake/yr_cl_deps.c launcher in front of cl. The
rem launcher rewrites the prefix cl prints in any console codepage to those
rem bytes, so a plain "cmake --build" from a 949 console records header deps
rem too. build.bat still checks each folder before building.
set "VSLANG=1033"

rem ---------------------------------------------------------------- MSVC
rem Already inside a developer prompt: use it as is.
set "YR_VCVARS="
where cl.exe >nul 2>&1
if not errorlevel 1 goto :vc_done

set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if exist "%VSWHERE%" (
    for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath 2^>nul`) do (
        if exist "%%i\VC\Auxiliary\Build\vcvars64.bat" set "YR_VCVARS=%%i\VC\Auxiliary\Build\vcvars64.bat"
    )
)
rem Some installs have no working vswhere. Scan the install roots directly.
if not defined YR_VCVARS (
    for %%p in ("%ProgramFiles%\Microsoft Visual Studio" "%ProgramFiles(x86)%\Microsoft Visual Studio") do (
        if exist "%%~p" (
            for /f "delims=" %%f in ('dir /b /s /a-d "%%~p\vcvars64.bat" 2^>nul') do set "YR_VCVARS=%%f"
        )
    )
)
:vc_done

rem ---------------------------------------------------------------- emscripten
set "YR_EMSDK=%EMSDK%"
rem emscripten 6.x ships emcc.exe; older versions shipped emcc.bat.
if not defined YR_EMSDK (
    for /f "delims=" %%f in ('where emcc.exe 2^>nul') do call :up3 "%%f"
)
if not defined YR_EMSDK (
    for /f "delims=" %%f in ('where emcc.bat 2^>nul') do call :up3 "%%f"
)

rem ---------------------------------------------------------------- JDK 17 (android)
rem A stale JAVA_HOME pointing at Java 8 will not run Gradle 8, so the
rem Android Studio JBR wins when it is present.
set "YR_JDK=%JAVA_HOME%"
if exist "%ProgramFiles%\Android\Android Studio\jbr\bin\java.exe" (
    set "YR_JDK=%ProgramFiles%\Android\Android Studio\jbr"
)
goto :eof

:up3
rem emcc.bat lives in <emsdk>\upstream\emscripten, so go up two levels.
for %%a in ("%~dp1..") do for %%b in ("%%~fa\..") do set "YR_EMSDK=%%~fb"
goto :eof
