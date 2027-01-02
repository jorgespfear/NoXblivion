# NoXblivion: lo comun del instalador y del actualizador de Windows (PowerShell 5.1).
# Variables solo para pruebas: NOX_DISTRO, NOX_BASE, NOX_IDIOMA (es|en), NOX_SIMULA y NOX_ELIGE (lo que se "elige" en la ventana al simular).
# NOX_SIMULA finge (no ejecuta nada que cambie algo): ok, instalado, sin_wsl, reinicio, sin_virtualizacion, 404, huella_mala, a_medias, metodo_viejo.

$ErrorActionPreference = 'Stop'
$script:Sim = @()
if ($env:NOX_SIMULA) { $script:Sim = @($env:NOX_SIMULA.Split(',') | ForEach-Object { $_.Trim().ToLower() }) }
$script:Simulando = $script:Sim.Count -gt 0
if ($script:Simulando) { [Console]::OutputEncoding = New-Object Text.UTF8Encoding($false) }
$env:WSL_UTF8 = '1'

$script:Distro = 'NoXblivion'
if ($env:NOX_DISTRO) { $script:Distro = $env:NOX_DISTRO }
$script:Base = $null
if ($env:NOX_BASE) { $script:Base = $env:NOX_BASE } elseif ($env:LOCALAPPDATA) { $script:Base = Join-Path $env:LOCALAPPDATA 'NoXblivion' }
# en simulacion sin NOX_BASE no se escribe ni el registro
$script:Escribe = (-not $script:Simulando) -or [bool]$env:NOX_BASE
$script:Registro = Join-Path $script:Base 'instalador.log'
$script:Raiz = (Resolve-Path -LiteralPath (Join-Path $PSScriptRoot '..\..')).ProviderPath

$script:SysDir = Join-Path $env:SystemRoot 'System32'
if ([Environment]::Is64BitOperatingSystem -and -not [Environment]::Is64BitProcess) { $script:SysDir = Join-Path $env:SystemRoot 'Sysnative' }
$script:WslExe = Join-Path $script:SysDir 'wsl.exe'

$script:UrlImagen = 'https://releases.ubuntu.com/26.04.1/ubuntu-26.04.1-wsl-amd64.wsl'
$script:ShaImagen = '48d56724b5c8e60f24893e83e73bbb58c60b3ca22fba3da977075420acd54104'
$script:UrlLista = 'https://raw.githubusercontent.com/microsoft/WSL/master/distributions/DistributionInfo.json'

# ---- textos
$script:Textos = @{
 es = @{
  titulo = 'Instalador de NoXblivion {0}'
  titulo_act = 'Actualizador de NoXblivion'
  si_no_s = '(S/n)'; si_no_n = '(s/N)'
  elige_xex = 'Elige el fichero default.xex de tu disco de Oblivion'
  filtro_xex = 'Juego de Xbox 360 (*.xex)|*.xex|Todos los ficheros (*.*)|*.*'
  sin_xex = 'No has elegido ningún fichero.'
  no_existe = 'No encuentro este fichero: {0}'
  no_existe_que = 'Arrastra el default.xex (o la carpeta del disco) sobre NoXblivion-Installer.bat.'
  elige_otro = 'No encuentro "{0}": elige el default.xex en la ventana.'
  ruta_red = 'Esta ruta es de red y no sirve: {0}'
  ruta_red_que = 'Copia la carpeta a un disco de este PC (por ejemplo C:) y vuelve a probar.'
  comprobando = 'Comprobando default.xex...'
  xex_ok = 'default.xex correcto.'
  xex_mal = 'Este default.xex no es la versión que hace falta.'
  xex_mal_que = 'Se necesita el disco 1 de Oblivion Game of the Year (GOTY) de Xbox 360, sin actualizaciones. No vale la versión de PC ni la de PS3.'
  req = 'Comprobando el PC...'
  req_arm = 'Este PC tiene un procesador ARM o de 32 bits y NoXblivion no se puede generar aquí.'
  req_arm_que = 'Usa un PC con Windows de 64 bits (Intel o AMD).'
  req_ver = 'Tu Windows es demasiado antiguo (versión {0}).'
  req_ver_que = 'Actualiza Windows (hace falta Windows 10 versión 2004 o posterior).'
  req_virt = 'La virtualización está apagada en este PC.'
  req_virt_que = 'Hay que encenderla en la BIOS/UEFI: suele llamarse "Intel Virtualization Technology", "VT-x" o "SVM Mode". Después vuelve a abrir el instalador.'
  req_disco = 'No hay sitio suficiente en la unidad {0}: hacen falta {1} GB y quedan {2} GB.'
  req_disco_que = 'Libera espacio y vuelve a abrir el instalador.'
  usar_vieja = 'Ya tienes NoXblivion instalado en "{0}" (el método anterior). ¿Seguir usándolo?'
  pregunta_datos = '¿Copiar también los datos del juego (unos 6 GB) a la carpeta para la tarjeta SD?'
  pregunta_wsl = 'Hace falta instalar WSL (el Linux de Windows). Windows pedirá permiso de administrador. ¿Instalarlo ahora?'
  wsl_cancelado = 'Sin WSL no se puede continuar. No se ha cambiado nada.'
  wsl_instalando = 'Instalando WSL (acepta la ventana de permiso)...'
  wsl_fallo = 'No se ha podido instalar WSL ({0}).'
  wsl_fallo_que = 'Actualiza Windows y vuelve a probar. También puedes abrir PowerShell como administrador y ejecutar: wsl --install --no-distribution'
  wsl_sigue_mal = 'WSL sigue sin funcionar después de reiniciar.'
  wsl_sigue_mal_que = 'Instala las actualizaciones de Windows y comprueba que la virtualización está encendida en la BIOS.'
  reiniciar = 'Hay que reiniciar el PC. Después, el instalador seguirá solo.'
  reiniciar_manual = 'Hay que reiniciar el PC. Después, vuelve a arrastrar el default.xex sobre el instalador.'
  reiniciar_ahora = '¿Reiniciar ahora? (guarda antes lo que tengas abierto)'
  reiniciar_luego = 'De acuerdo. Reinicia cuando quieras.'
  solo = 'No hay más preguntas hasta el final: puedes dejarlo solo.'
  bajando = 'Descargando Ubuntu (unos 400 MB)...'
  bajada_404 = 'Esa descarga ya no existe; busco la nueva...'
  bajada_mal = 'No se ha podido descargar Ubuntu.'
  bajada_mal_que = 'Comprueba tu conexión a Internet y vuelve a abrir el instalador: seguirá donde se quedó.'
  huella_mal = 'El fichero descargado está dañado (no coincide la huella) y se ha borrado.'
  huella_mal_que = 'Vuelve a abrir el instalador para descargarlo de nuevo.'
  importando = 'Creando el Linux propio de NoXblivion (no toca los que ya tengas)...'
  importar_mal = 'No se ha podido crear el Linux de NoXblivion.'
  importar_mal_que = 'Ejecuta "wsl --update" en PowerShell, reinicia el PC y vuelve a probar.'
  configurando = 'Preparando el Linux de NoXblivion...'
  configurar_mal = 'No se ha podido preparar el Linux de NoXblivion.'
  distro_mal = 'El Linux "{0}" no arranca.'
  distro_mal_que = 'Reinicia el PC y vuelve a probar.'
  ve_mal = 'El Linux de Windows no puede leer la carpeta del instalador o tu default.xex.'
  ve_mal_que = 'Copia las dos cosas a una carpeta del disco C: y vuelve a probar.'
  compilando = 'Generando el juego. La primera vez tarda bastante (los mensajes siguientes salen en inglés).'
  compilar_mal = 'La generación ha fallado.'
  compilar_mal_que = 'Lee las últimas líneas de arriba, comprueba tu conexión a Internet y vuelve a abrir el instalador: no repite lo ya hecho.'
  listo = 'Listo. La carpeta para la tarjeta SD es: {0}'
  unidades = 'Tarjetas y memorias conectadas:'
  sin_unidades = 'No veo ninguna tarjeta SD conectada.'
  elige_unidad = 'Escribe la letra de la tarjeta SD, o pulsa Enter para copiar a mano'
  a_mano = 'Copia el CONTENIDO de la carpeta SD_NoXblivion a la raíz de la tarjeta SD.'
  unidad_no = 'Esa letra no está en la lista.'
  unidad_formato = 'La tarjeta {0} no es FAT32 ni exFAT.'
  unidad_sitio = 'No cabe en {0}: hacen falta {1} GB y quedan {2} GB.'
  confirma_copia = '¿Copiar a {0} "{1}" ({2} GB)? No se borra nada de la tarjeta.'
  copiando = 'Copiando a la tarjeta SD...'
  copia_ok = 'Copiado. Expulsa la tarjeta desde Windows antes de sacarla.'
  copia_mal = 'La copia a la tarjeta ha fallado (código {0}).'
  copia_mal_que = 'Vuelve a probar o copia a mano el contenido de la carpeta SD_NoXblivion.'
  quitar_nada = 'No hay ningún Linux de NoXblivion instalado.'
  quitar_ajeno = 'Existe un Linux llamado NoXblivion, pero no puedo comprobar que lo creara este instalador. No lo borro.'
  quitar_pregunta = '¿Borrar el Linux propio de NoXblivion y sus ficheros temporales? (tu carpeta SD_NoXblivion no se toca)'
  quitar_mal = 'No se ha podido borrar.'
  quitar_ok = 'Borrado. WSL y tus otros Linux no se han tocado.'
  cancelado = 'Cancelado. No se ha cambiado nada.'
  error = 'ERROR'; que = 'Qué hacer'; registro = 'Registro'
  inesperado = 'Algo ha fallado: {0}'
  pulsa = 'Pulsa Enter para cerrar'
  act_sin = 'Todavía no hay nada instalado.'
  act_sin_que = 'Abre primero NoXblivion-Installer.bat.'
  act_mal = 'El actualizador ha terminado con un error.'
  act_mal_que = 'Lee el mensaje de arriba.'
 }
 en = @{
  titulo = 'NoXblivion installer {0}'
  titulo_act = 'NoXblivion updater'
  si_no_s = '(Y/n)'; si_no_n = '(y/N)'
  elige_xex = 'Choose the default.xex file of your Oblivion disc'
  filtro_xex = 'Xbox 360 game (*.xex)|*.xex|All files (*.*)|*.*'
  sin_xex = 'No file chosen.'
  no_existe = 'Cannot find this file: {0}'
  no_existe_que = 'Drag default.xex (or the disc folder) onto NoXblivion-Installer.bat.'
  elige_otro = 'Cannot find "{0}": choose default.xex in the window.'
  ruta_red = 'This is a network path and will not work: {0}'
  ruta_red_que = 'Copy the folder to a drive of this PC (for example C:) and try again.'
  comprobando = 'Checking default.xex...'
  xex_ok = 'default.xex is correct.'
  xex_mal = 'This default.xex is not the version that is needed.'
  xex_mal_que = 'You need disc 1 of Oblivion Game of the Year (GOTY) for Xbox 360, without updates. The PC and PS3 versions do not work.'
  req = 'Checking this PC...'
  req_arm = 'This PC has an ARM or 32-bit processor and NoXblivion cannot be built here.'
  req_arm_que = 'Use a PC with 64-bit Windows (Intel or AMD).'
  req_ver = 'Your Windows is too old (version {0}).'
  req_ver_que = 'Update Windows (Windows 10 version 2004 or later is needed).'
  req_virt = 'Virtualisation is turned off on this PC.'
  req_virt_que = 'Turn it on in the BIOS/UEFI: it is usually called "Intel Virtualization Technology", "VT-x" or "SVM Mode". Then open the installer again.'
  req_disco = 'Not enough space on drive {0}: {1} GB are needed and {2} GB are free.'
  req_disco_que = 'Free some space and open the installer again.'
  usar_vieja = 'NoXblivion is already set up in "{0}" (the previous method). Keep using it?'
  pregunta_datos = 'Also copy the game data (about 6 GB) into the folder for the SD card?'
  pregunta_wsl = 'WSL (Linux for Windows) has to be installed. Windows will ask for administrator permission. Install it now?'
  wsl_cancelado = 'Without WSL it cannot go on. Nothing has been changed.'
  wsl_instalando = 'Installing WSL (accept the permission window)...'
  wsl_fallo = 'WSL could not be installed ({0}).'
  wsl_fallo_que = 'Update Windows and try again. You can also open PowerShell as administrator and run: wsl --install --no-distribution'
  wsl_sigue_mal = 'WSL still does not work after restarting.'
  wsl_sigue_mal_que = 'Install the Windows updates and check that virtualisation is turned on in the BIOS.'
  reiniciar = 'The PC has to restart. The installer will go on by itself afterwards.'
  reiniciar_manual = 'The PC has to restart. Afterwards, drag default.xex onto the installer again.'
  reiniciar_ahora = 'Restart now? (save your work first)'
  reiniciar_luego = 'All right. Restart whenever you like.'
  solo = 'No more questions until the end: you can leave it alone.'
  bajando = 'Downloading Ubuntu (about 400 MB)...'
  bajada_404 = 'That download no longer exists; looking for the new one...'
  bajada_mal = 'Ubuntu could not be downloaded.'
  bajada_mal_que = 'Check your Internet connection and open the installer again: it resumes where it stopped.'
  huella_mal = 'The downloaded file is damaged (checksum mismatch) and has been deleted.'
  huella_mal_que = 'Open the installer again to download it once more.'
  importando = 'Creating the NoXblivion Linux (your own ones are not touched)...'
  importar_mal = 'The NoXblivion Linux could not be created.'
  importar_mal_que = 'Run "wsl --update" in PowerShell, restart the PC and try again.'
  configurando = 'Setting up the NoXblivion Linux...'
  configurar_mal = 'The NoXblivion Linux could not be set up.'
  distro_mal = 'The Linux "{0}" does not start.'
  distro_mal_que = 'Restart the PC and try again.'
  ve_mal = 'Linux for Windows cannot read the installer folder or your default.xex.'
  ve_mal_que = 'Copy both to a folder on drive C: and try again.'
  compilando = 'Building the game. The first time takes a while.'
  compilar_mal = 'The build failed.'
  compilar_mal_que = 'Read the last lines above, check your Internet connection and open the installer again: finished steps are not repeated.'
  listo = 'Done. The folder for the SD card is: {0}'
  unidades = 'Connected cards and sticks:'
  sin_unidades = 'I cannot see any SD card.'
  elige_unidad = 'Type the letter of the SD card, or press Enter to copy it yourself'
  a_mano = 'Copy the CONTENTS of the SD_NoXblivion folder to the root of the SD card.'
  unidad_no = 'That letter is not in the list.'
  unidad_formato = 'The card {0} is neither FAT32 nor exFAT.'
  unidad_sitio = 'It does not fit on {0}: {1} GB are needed and {2} GB are free.'
  confirma_copia = 'Copy to {0} "{1}" ({2} GB)? Nothing on the card is deleted.'
  copiando = 'Copying to the SD card...'
  copia_ok = 'Copied. Eject the card from Windows before removing it.'
  copia_mal = 'Copying to the card failed (code {0}).'
  copia_mal_que = 'Try again or copy the contents of the SD_NoXblivion folder yourself.'
  quitar_nada = 'There is no NoXblivion Linux installed.'
  quitar_ajeno = 'There is a Linux called NoXblivion, but I cannot confirm this installer created it. It is not removed.'
  quitar_pregunta = 'Remove the NoXblivion Linux and its temporary files? (your SD_NoXblivion folder is not touched)'
  quitar_mal = 'It could not be removed.'
  quitar_ok = 'Removed. WSL and your other Linux systems were not touched.'
  cancelado = 'Cancelled. Nothing has been changed.'
  error = 'ERROR'; que = 'What to do'; registro = 'Log'
  inesperado = 'Something failed: {0}'
  pulsa = 'Press Enter to close'
  act_sin = 'Nothing is installed yet.'
  act_sin_que = 'Open NoXblivion-Installer.bat first.'
  act_mal = 'The updater ended with an error.'
  act_mal_que = 'Read the message above.'
 }
}
$idioma = (Get-UICulture).TwoLetterISOLanguageName
if ($env:NOX_IDIOMA) { $idioma = $env:NOX_IDIOMA }
if ($idioma -ne 'es') { $idioma = 'en' }
$script:Msg = $script:Textos[$idioma]

# ---- mensajes, registro y errores
function T([string]$clave) { if ($args.Count) { return ($script:Msg[$clave] -f $args) } return $script:Msg[$clave] }

function Write-NoxLog([string]$texto) {
  if (-not $script:Escribe) { return }
  try {
    if (-not (Test-Path -LiteralPath $script:Base)) { [void](New-Item -ItemType Directory -Force -Path $script:Base) }
    Add-Content -LiteralPath $script:Registro -Value ('{0}  {1}' -f (Get-Date -Format 'yyyy-MM-dd HH:mm:ss'), $texto) -Encoding UTF8
  } catch { }
}
function Say([string]$texto, [string]$color) {
  if ($color) { Write-Host $texto -ForegroundColor $color } else { Write-Host $texto }
  Write-NoxLog $texto
}
function Say-Sim([string]$texto) { Say ('[SIM] ' + $texto) 'DarkGray' }

# corta con un mensaje claro; lo recoge Invoke-NoxPrincipal
function Stop-Nox([string]$mensaje, [string]$hacer, [int]$codigo = 1) {
  $e = New-Object ApplicationException($mensaje)
  $e.Data['hacer'] = $hacer; $e.Data['codigo'] = $codigo
  throw $e
}
# no asignar su resultado: capturaria la salida de los programas; el codigo queda en $script:Codigo
function Invoke-NoxPrincipal([scriptblock]$cuerpo) {
  $script:Codigo = 0
  try { & $cuerpo }
  catch {
    $e = $_.Exception
    if ($e -is [ApplicationException]) { $msg = $e.Message; $hacer = $e.Data['hacer']; $script:Codigo = [int]$e.Data['codigo'] }
    else { $msg = (T 'inesperado' $e.Message); $hacer = ''; $script:Codigo = 1; Write-NoxLog $_.ScriptStackTrace }
    Write-Host ''
    if ($script:Codigo -eq 2) { Say $msg 'Yellow' } else { Say ((T 'error') + ': ' + $msg) 'Red' }
    if ($hacer) { Say ((T 'que') + ': ' + $hacer) }
    if ($script:Codigo -ne 2 -and $script:Escribe) { Write-Host ((T 'registro') + ': ' + $script:Registro) }
  }
}

function Read-NoxSiNo([string]$pregunta, [bool]$porDefecto) {
  $op = T 'si_no_n'; if ($porDefecto) { $op = T 'si_no_s' }
  Write-Host ''
  $r = Read-Host ($pregunta + ' ' + $op)
  $si = $porDefecto
  if ($r -and $r.Trim()) { $si = $r.Trim() -match '^(s|si|sí|y|yes)$' }
  Write-NoxLog ($pregunta + ' -> ' + $si)
  return $si
}

# ---- ejecutar programas
# comillas segun las reglas de CommandLineToArgvW (PowerShell 5.1 las rompe al pasar argumentos)
function ConvertTo-NoxArg([string]$a) {
  if ($a.Length -gt 0 -and $a -notmatch '[\s"]') { return $a }
  $s = $a -replace '(\\*)"', '$1$1\"'
  $s = $s -replace '(\\+)$', '$1$1'
  return '"' + $s + '"'
}
# sin -Capturar el programa usa la consola tal cual (salida en directo y teclado)
function Invoke-Nox([string]$exe, [string[]]$argumentos, [switch]$Capturar, [switch]$SoloSalida) {
  $p = New-Object Diagnostics.ProcessStartInfo
  $p.FileName = $exe
  $p.Arguments = (@($argumentos) | ForEach-Object { ConvertTo-NoxArg $_ }) -join ' '
  $p.UseShellExecute = $false
  if ($Capturar -or $SoloSalida) { $p.RedirectStandardOutput = $true; $p.StandardOutputEncoding = [Text.Encoding]::UTF8 }
  if ($Capturar) { $p.RedirectStandardError = $true; $p.StandardErrorEncoding = [Text.Encoding]::UTF8; $p.RedirectStandardInput = $true }
  $pr = [Diagnostics.Process]::Start($p)
  $sal = ''; $err = $null
  if ($Capturar) { $pr.StandardInput.Close(); $err = $pr.StandardError.ReadToEndAsync() }
  if ($p.RedirectStandardOutput) { $sal = $pr.StandardOutput.ReadToEnd() }
  $pr.WaitForExit()
  if ($err) { [void]$err.Result }
  return @{ Codigo = $pr.ExitCode; Salida = ($sal -replace "`0", '' -replace ([string][char]0xFEFF), '') }
}

# ---- WSL (solo codigos de salida y "wsl -l -q": los textos vienen traducidos)
function Invoke-NoxWsl([string[]]$argumentos) {
  if ($script:Simulando) {
    Say-Sim ('wsl.exe ' + ((@($argumentos) | ForEach-Object { ConvertTo-NoxArg $_ }) -join ' '))
    return @{ Codigo = 0; Salida = '' }
  }
  Write-NoxLog ('wsl.exe ' + (@($argumentos) -join ' '))
  $r = Invoke-Nox $script:WslExe $argumentos
  Write-NoxLog ('-> ' + $r.Codigo)
  return $r
}
function Test-NoxVmp {
  try { $f = Get-CimInstance Win32_OptionalFeature -Filter "Name='VirtualMachinePlatform'"; if ($f) { return $f.InstallState -eq 1 } } catch { }
  return $true
}
$script:SimWslInstalado = $false
function Test-NoxWsl {
  if ($script:Simulando) {
    if ($script:Sim -contains 'reinicio') { return $false }
    if ($script:Sim -contains 'sin_wsl') { return $script:SimWslInstalado }
    return $true
  }
  if (-not (Test-Path -LiteralPath $script:WslExe)) { return $false }
  return ((Invoke-Nox $script:WslExe @('--status') -Capturar).Codigo -eq 0) -and (Test-NoxVmp)
}
function ConvertFrom-NoxLista([string]$texto) {
  return @($texto -split "`r?`n" | ForEach-Object { ($_ -replace "`0", '').Trim([char]0xFEFF, ' ', "`t", "`r") } | Where-Object { $_ })
}
function Get-NoxDistros {
  if ($script:Simulando) {
    if (($script:Sim -contains 'a_medias') -or ($script:Sim -contains 'instalado')) { return @('Ubuntu', $script:Distro) }
    if ($script:Sim -contains 'metodo_viejo') { return @('Ubuntu') }
    return @()
  }
  $r = Invoke-Nox $script:WslExe @('-l', '-q') -Capturar
  if ($r.Codigo -ne 0) { return @() }   # sin distribuciones devuelve error
  return (ConvertFrom-NoxLista $r.Salida)
}
function Test-NoxArranca([string]$distro) {
  if ($script:Simulando) { return $true }
  return (Invoke-Nox $script:WslExe @('-d', $distro, '-u', 'root', '-e', 'true') -Capturar).Codigo -eq 0
}
function Test-NoxMarca([string]$distro) {
  if ($script:Simulando) { return ($script:Sim -notcontains 'a_medias') }
  return (Invoke-Nox $script:WslExe @('-d', $distro, '-u', 'root', '-e', 'test', '-f', '/etc/noxblivion-distro') -Capturar).Codigo -eq 0
}
# la distribucion por defecto, si es WSL 2 y ya tiene ~/noxblivion/work (metodo anterior); si no, $null
$script:GuionVieja = 'test -d "$HOME/noxblivion/work" && uname -r | grep -qiE "wsl2|microsoft-standard" && printf %s "$WSL_DISTRO_NAME"'
function Get-NoxDistroVieja {
  if ($script:Simulando) { if ($script:Sim -contains 'metodo_viejo') { return 'Ubuntu' }; return $null }
  $r = Invoke-Nox $script:WslExe @('-e', 'sh', '-c', $script:GuionVieja) -Capturar
  if ($r.Codigo -eq 0 -and $r.Salida.Trim()) { return $r.Salida.Trim() }
  return $null
}
# regla comun: la propia si existe; si no, la de siempre con el metodo viejo; si no, una nueva
function Select-NoxDistro([string[]]$distros, [string]$propia, [string]$vieja) {
  if (@($distros) -contains $propia) { return @{ Nombre = $propia; Tipo = 'propia' } }
  if ($vieja) { return @{ Nombre = $vieja; Tipo = 'vieja' } }
  return @{ Nombre = $propia; Tipo = 'nueva' }
}

# ---- default.xex y datos
function ConvertTo-NoxRuta([string]$ruta) {
  $r = $ruta.Trim().Trim('"')    # "D:\" llega como D:" al pasar por el .bat
  if ($r -match '^[A-Za-z]:$') { $r += '\' }
  return $r
}
# el default.xex de un fichero o carpeta; $null si no esta
function Find-NoxXex([string]$ruta) {
  $r = ConvertTo-NoxRuta $ruta
  if (-not $r) { return $null }
  try {
    if (Test-Path -LiteralPath $r -PathType Container) { $r = [IO.Path]::Combine($r, 'default.xex') }
    if (Test-Path -LiteralPath $r -PathType Leaf) { return (Get-Item -LiteralPath $r -Force).FullName }
  } catch { Write-NoxLog "ruta rara: $($_.Exception.Message)" }
  return $null
}
function Resolve-NoxXex([string]$ruta) {
  if (-not (ConvertTo-NoxRuta $ruta)) { return $null }
  $x = Find-NoxXex $ruta
  if (-not $x) { Stop-Nox (T 'no_existe' (ConvertTo-NoxRuta $ruta)) (T 'no_existe_que') }
  return $x
}
# las huellas admitidas estan en install.sh
function Get-NoxHuellas([string]$installSh) {
  $t = [IO.File]::ReadAllText($installSh)
  return @([regex]::Matches($t, '(?m)^SHA(?:_USA)?=([0-9a-f]{64})') | ForEach-Object { $_.Groups[1].Value })
}
function Test-NoxXex([string]$xex, [string]$installSh) {
  $h = (Get-FileHash -LiteralPath $xex -Algorithm SHA256).Hash.ToLower()
  Write-NoxLog "sha256 $h  $xex"
  return (@(Get-NoxHuellas $installSh) -contains $h)
}
function Find-NoxDatos([string]$carpeta) {
  foreach ($c in @($carpeta, (Join-Path $carpeta 'disco1'))) {
    if ((Test-Path -LiteralPath (Join-Path $c 'data') -PathType Container) -and (Test-Path -LiteralPath (Join-Path $c 'data2') -PathType Container)) { return $c }
  }
  return $null
}

# ---- requisitos
function Get-NoxSistema {
  if ($script:Simulando) { return @{ Arq = 9; Version = '10.0.19045'; Virt = ($script:Sim -notcontains 'sin_virtualizacion') } }
  $os = Get-CimInstance Win32_OperatingSystem
  $cpu = @(Get-CimInstance Win32_Processor)[0]
  $virt = [bool](Get-CimInstance Win32_ComputerSystem).HypervisorPresent -or [bool]$cpu.VirtualizationFirmwareEnabled
  return @{ Arq = [int]$cpu.Architecture; Version = $os.Version; Virt = $virt }
}
function Test-NoxSistema($s) {
  if ($s.Arq -ne 9) { Stop-Nox (T 'req_arm') (T 'req_arm_que') }        # 9 = AMD64, 12 = ARM64
  if ([version]$s.Version -lt [version]'10.0.19041') { Stop-Nox (T 'req_ver' $s.Version) (T 'req_ver_que') }
  if (-not $s.Virt) { Stop-Nox (T 'req_virt') (T 'req_virt_que') }
}
function Test-NoxEspacio([string]$ruta, [int]$gb) {
  if ($script:Simulando) { return }
  $u = [IO.Path]::GetPathRoot($ruta)
  if ($u -notmatch '^[A-Za-z]:') { return }
  $libre = (New-Object IO.DriveInfo($u)).AvailableFreeSpace
  if ($libre -lt $gb * 1GB) { Stop-Nox (T 'req_disco' $u $gb ([math]::Floor($libre / 1GB))) (T 'req_disco_que') }
}

# ---- reinicio: valor de RunOnce (limite de 260 caracteres); los datos van en seguir.json
function Get-NoxRunOnce([string]$ps1) {
  $v = 'powershell.exe -NoProfile -ExecutionPolicy Bypass -STA -File "' + $ps1 + '" /continuar'
  if ($v.Length -gt 260) { return $null }
  return $v
}

# ---- descarga de Ubuntu
function Test-NoxHash([string]$fichero, [string]$sha) {
  return (Test-Path -LiteralPath $fichero) -and ((Get-FileHash -LiteralPath $fichero -Algorithm SHA256).Hash -eq $sha)
}
# devuelve ok, 404 o mal
function Get-NoxFichero([string]$url, [string]$destino) {
  $curl = Join-Path $script:SysDir 'curl.exe'
  if (Test-Path -LiteralPath $curl) {
    for ($i = 0; $i -lt 2; $i++) {
      $r = Invoke-Nox $curl @('-C', '-', '--fail', '-L', '--proto', '=https', '--retry', '3', '-o', $destino, '-w', '%{http_code}', $url) -SoloSalida
      Write-NoxLog "curl $url -> $($r.Codigo) http $($r.Salida)"
      if ($r.Codigo -eq 0) { return 'ok' }
      if ($r.Salida -eq '404') { return '404' }
      # no se puede reanudar (ya entero o distinto): se empieza de cero una vez
      if ($r.Salida -eq '416' -or $r.Codigo -eq 33 -or $r.Codigo -eq 36) { Remove-Item -LiteralPath $destino -Force -ErrorAction SilentlyContinue; continue }
      return 'mal'
    }
    return 'mal'
  }
  try { [Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12; Start-BitsTransfer -Source $url -Destination $destino; return 'ok' }
  catch {
    Write-NoxLog "BITS: $($_.Exception.Message)"
    try { $q = [Net.WebRequest]::Create($url); $q.Method = 'HEAD'; $q.GetResponse().Close() }
    catch { if ($_.Exception.InnerException.Response -and [int]$_.Exception.InnerException.Response.StatusCode -eq 404) { return '404' } }
    return 'mal'
  }
}
function Get-NoxAlternativaDe([string]$json) {
  $j = $json | ConvertFrom-Json
  $d = @($j.ModernDistributions.Ubuntu | Where-Object { $_.Name -eq 'Ubuntu-26.04' })[0]
  if (-not $d) { return $null }
  $url = [string]$d.Amd64Url.Url; $sha = ([string]$d.Amd64Url.Sha256).ToLower() -replace '^0x', ''
  $u = $null
  if (-not [Uri]::TryCreate($url, [UriKind]::Absolute, [ref]$u)) { return $null }
  if ($u.Scheme -ne 'https' -or @('releases.ubuntu.com', 'cdimage.ubuntu.com') -notcontains $u.Host -or $sha -notmatch '^[0-9a-f]{64}$') { return $null }
  return @{ Url = $u.AbsoluteUri; Sha = $sha }
}
function Get-NoxImagen([string]$carpeta) {
  $url = $script:UrlImagen; $sha = $script:ShaImagen
  for ($vuelta = 0; $vuelta -lt 2; $vuelta++) {
    $f = Join-Path $carpeta ('ubuntu-' + $sha.Substring(0, 8) + '.wsl'); $parte = $f + '.parte'
    Say (T 'bajando') 'Cyan'
    if ($script:Simulando) {
      Say-Sim "curl.exe -C - --fail -L -o `"$parte`" $url"
      $r = 'ok'; if ($script:Sim -contains '404' -and $vuelta -eq 0) { $r = '404' }
    } else {
      if (Test-NoxHash $f $sha) { return $f }
      if (Test-NoxHash $parte $sha) { $r = 'ok' } else { $r = Get-NoxFichero $url $parte }
    }
    if ($r -eq 'ok') {
      $bien = if ($script:Simulando) { $script:Sim -notcontains 'huella_mala' } else { Test-NoxHash $parte $sha }
      if (-not $bien) {
        if ($script:Simulando) { Say-Sim "Remove-Item `"$parte`"" } else { Remove-Item -LiteralPath $parte -Force }
        Stop-Nox (T 'huella_mal') (T 'huella_mal_que')
      }
      if (-not $script:Simulando) { Move-Item -LiteralPath $parte -Destination $f -Force }
      return $f
    }
    if ($r -ne '404' -or $vuelta -gt 0) { break }
    Say (T 'bajada_404') 'Yellow'
    $a = $null
    try {
      if ($script:Simulando) {
        Say-Sim "GET $script:UrlLista"
        $json = '{"ModernDistributions":{"Ubuntu":[{"Name":"Ubuntu-26.04","Amd64Url":{"Url":"https://releases.ubuntu.com/26.04.2/ubuntu-26.04.2-wsl-amd64.wsl","Sha256":"' + ('ab' * 32) + '"}}]}}'
      } else {
        [Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12
        $json = (New-Object Net.WebClient).DownloadString($script:UrlLista)
      }
      $a = Get-NoxAlternativaDe $json
    } catch { Write-NoxLog "lista: $($_.Exception.Message)" }
    if (-not $a) { break }
    $url = $a.Url; $sha = $a.Sha
  }
  Stop-Nox (T 'bajada_mal') (T 'bajada_mal_que')
}

# ---- tarjeta SD
function Get-NoxUnidades {
  if ($script:Simulando) { return @(@{ Letra = 'E:'; Nombre = 'SD_PRUEBA'; Total = [long]64GB; Libre = [long]50GB; Formato = 'exFAT' }) }
  return @(Get-CimInstance Win32_LogicalDisk -Filter 'DriveType=2' | Where-Object { $_.Size } |
    ForEach-Object { @{ Letra = $_.DeviceID; Nombre = [string]$_.VolumeName; Total = [long]$_.Size; Libre = [long]$_.FreeSpace; Formato = [string]$_.FileSystem } })
}
# lo que no se pisa si ya esta en la tarjeta, y lo que nunca se copia
function Get-NoxExcluidos([string]$origen, [string]$destino) {
  $fich = @(); $carp = @((Join-Path $origen 'oblivion\disco1.parte'))
  foreach ($n in @('oblivion\config.txt', 'oblivion\ajustes.txt')) {
    if (Test-Path -LiteralPath ([IO.Path]::Combine($destino, $n))) { $fich += (Join-Path $origen $n) }
  }
  if (Test-Path -LiteralPath ([IO.Path]::Combine($destino, 'oblivion\hdd'))) { $carp += (Join-Path $origen 'oblivion\hdd') }
  return @{ Ficheros = $fich; Carpetas = $carp }
}
function Get-NoxFalta([string]$origen, [string]$destino) {
  $x = Get-NoxExcluidos $origen $destino; $suma = [long]0
  foreach ($f in @(Get-ChildItem -LiteralPath $origen -Recurse -File -Force)) {
    if ($x.Ficheros -contains $f.FullName) { continue }
    if (@($x.Carpetas | Where-Object { $f.FullName.StartsWith($_ + '\', [StringComparison]::OrdinalIgnoreCase) }).Count) { continue }
    $d = [IO.Path]::Combine($destino, $f.FullName.Substring($origen.Length).TrimStart('\'))
    if (Test-Path -LiteralPath $d) { $suma += [math]::Max([long]0, [long]($f.Length - (Get-Item -LiteralPath $d -Force).Length)) } else { $suma += $f.Length }
  }
  return $suma
}
# robocopy /E y nada mas: nunca /MIR ni /PURGE. Codigos < 8 = bien.
function Copy-NoxSd([string]$origen, [string]$destino) {
  $x = Get-NoxExcluidos $origen $destino
  $a = @($origen, $destino, '/E', '/FFT', '/R:1', '/W:2', '/NDL', '/NJH')
  if ($x.Ficheros.Count) { $a += '/XF'; $a += $x.Ficheros }
  $a += '/XD'; $a += $x.Carpetas
  if ($script:Simulando) { Say-Sim ('robocopy.exe ' + (($a | ForEach-Object { ConvertTo-NoxArg $_ }) -join ' ')); return 1 }
  Write-NoxLog ('robocopy ' + ($a -join ' '))
  return (Invoke-Nox (Join-Path $script:SysDir 'robocopy.exe') $a).Codigo
}
