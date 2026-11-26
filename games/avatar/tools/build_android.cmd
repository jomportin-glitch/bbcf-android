@echo off
rem Android build of Avatar Legends: The Fighting Game (libavatar.so + libavatarimport.so + private\avatar\apk_nce\avatar.apk).
rem Usage: build_android.cmd [-Nce] [-Install] [-Release]
setlocal
cd /d "%~dp0..\..\.."
if exist "%CD%\private\venv\Scripts" set "PATH=%CD%\private\venv\Scripts;%PATH%"
if exist "%CD%\private\third_party\Vulkan-Headers-1.4.357" set "VULKAN_SDK=%CD%\private\third_party\Vulkan-Headers-1.4.357"
powershell -NoProfile -ExecutionPolicy Bypass -File android\build_apk.ps1 -Game avatar %*
