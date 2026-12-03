@echo off
rem NoXblivion: arrastra tu default.xex (o la carpeta del disco) sobre este fichero. Usa WSL con Ubuntu.
rem NoXblivion: drag your default.xex (or the disc folder) onto this file. It uses WSL with Ubuntu.
setlocal DisableDelayedExpansion
chcp 65001 >nul
set "NOX_LANG=en"
for /f "tokens=3" %%L in ('reg query "HKCU\Control Panel\International" /v LocaleName 2^>nul ^| find "LocaleName"') do set "LOC=%%L"
if /i "%LOC:~0,2%"=="es" set "NOX_LANG=es"
wsl.exe -e true >nul 2>&1
if errorlevel 1 goto nowsl
set "XEX=%~1"
if defined XEX goto tengo
if "%NOX_LANG%"=="es" (set /p "XEX=Arrastra aqui tu default.xex y pulsa Intro: ") else (set /p "XEX=Drag your default.xex here and press Enter: ")
if not defined XEX goto fin
set "XEX=%XEX:"=%"
:tengo
if not exist "%XEX%" goto noesta
set "NOX_DIR=%~dp0."
set "NOX_XEX=%XEX%"
set "WSLENV=NOX_LANG:NOX_DIR/p:NOX_XEX/p"
wsl.exe -e bash -lc "cd \"$NOX_DIR\" && bash ./install.sh \"$NOX_XEX\""
goto fin
:nowsl
if "%NOX_LANG%"=="es" (
  echo Hace falta WSL con Ubuntu. Abre PowerShell como administrador, ejecuta:
  echo    wsl --install -d Ubuntu
  echo reinicia el PC, abre Ubuntu una vez para crear tu usuario y vuelve a probar.
) else (
  echo WSL with Ubuntu is required. Open PowerShell as administrator and run:
  echo    wsl --install -d Ubuntu
  echo restart the PC, open Ubuntu once to create your user, then try again.
)
goto fin
:noesta
echo ERROR: "%XEX%"
:fin
echo.
pause
