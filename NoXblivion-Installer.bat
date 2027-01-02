@echo off
rem NoXblivion: drag your default.xex (or the disc folder) onto this file.
setlocal DisableDelayedExpansion
powershell.exe -NoProfile -ExecutionPolicy Bypass -STA -File "%~dp0tools\windows\nox_installer.ps1" "%~1"
set "NOX_RC=%errorlevel%"
echo.
pause
exit /b %NOX_RC%
