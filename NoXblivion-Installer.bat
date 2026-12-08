@echo off
rem NoXblivion: drag your default.xex (or the disc folder) onto this file. It uses WSL with Ubuntu.
setlocal DisableDelayedExpansion
chcp 65001 >nul
wsl.exe -e true >nul 2>&1
if errorlevel 1 goto nowsl
set "XEX=%~1"
if defined XEX goto have
set /p "XEX=Drag your default.xex here and press Enter: "
if not defined XEX goto end
set "XEX=%XEX:"=%"
:have
if not exist "%XEX%" goto missing
set "NOX_DIR=%~dp0."
set "NOX_XEX=%XEX%"
set "WSLENV=NOX_DIR/p:NOX_XEX/p"
wsl.exe -e bash -lc "cd \"$NOX_DIR\" && bash ./install.sh \"$NOX_XEX\""
goto end
:nowsl
echo WSL with Ubuntu is required. Open PowerShell as administrator and run:
echo    wsl --install -d Ubuntu
echo then restart the PC, open Ubuntu once to create your user, and try again.
goto end
:missing
echo ERROR: file not found: "%XEX%"
:end
echo.
pause
