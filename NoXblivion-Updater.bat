@echo off
rem NoXblivion: downloads the newest version, builds it with your default.xex and sends it to the console over Wi-Fi.
setlocal DisableDelayedExpansion
chcp 65001 >nul
wsl.exe -e true >nul 2>&1
if errorlevel 1 goto nowsl
set "NOX_DIR=%~dp0."
set "NOX_XEX=%~1"
set "WSLENV=NOX_DIR/p"
if defined NOX_XEX set "WSLENV=NOX_DIR/p:NOX_XEX/p"
wsl.exe -e bash -lc "cd \"$NOX_DIR\" && bash ./update.sh ${NOX_XEX:+\"$NOX_XEX\"}"
goto end
:nowsl
echo WSL with Ubuntu is required. Run NoXblivion-Installer.bat first: it explains how to install it.
:end
echo.
pause
