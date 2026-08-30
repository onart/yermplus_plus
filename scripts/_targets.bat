@echo off
rem Buildable targets. Shared by build.bat / build_all.bat / run.bat.
rem Keep this file pure ASCII (see the note in _env.bat).
set "YR_TARGETS_WIN=win-vulkan win-d3d11 win-d3d12 win-gl3"
set "YR_TARGETS_WEB=web-webgl web-webgpu"
set "YR_TARGETS_ANDROID=android-vulkan android-gles3"
set "YR_TARGETS_ALL=%YR_TARGETS_WIN% %YR_TARGETS_WEB% %YR_TARGETS_ANDROID%"

rem CMakePresets.json preset names. Override YR_WIN_PRESET to use another
rem one, e.g. "set YR_WIN_PRESET=windows-vs" for a Visual Studio solution.
if not defined YR_WIN_PRESET set "YR_WIN_PRESET=windows"
if not defined YR_WEB_PRESET set "YR_WEB_PRESET=web"
goto :eof
