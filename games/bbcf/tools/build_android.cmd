@echo off
rem Android build of BlazBlue: Central Fiction (libbbcf.so + libbbcfimport.so + private\bbcf\apk_nce\bbcf.apk).
rem Usage: build_android.cmd [-Nce] [-Install] [-Release]
setlocal
cd /d "%~dp0..\..\.."
if exist "%CD%\private\venv\Scripts" set "PATH=%CD%\private\venv\Scripts;%PATH%"
if exist "%CD%\private\third_party\Vulkan-Headers-1.4.357" set "VULKAN_SDK=%CD%\private\third_party\Vulkan-Headers-1.4.357"
powershell -NoProfile -ExecutionPolicy Bypass -File android\build_apk.ps1 -Game bbcf %*
