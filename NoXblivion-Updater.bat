@echo off
rem NoXblivion: downloads the newest version, builds it with your default.xex and sends it to the console over Wi-Fi.
setlocal DisableDelayedExpansion
powershell.exe -NoProfile -ExecutionPolicy Bypass -STA -File "%~dp0tools\windows\nox_updater.ps1" "%~1"
set "NOX_RC=%errorlevel%"
echo.
pause
exit /b %NOX_RC%
