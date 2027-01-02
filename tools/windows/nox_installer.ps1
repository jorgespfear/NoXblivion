# NoXblivion: instalador para Windows. Lo abre NoXblivion-Installer.bat.
#   nox_installer.ps1 [default.xex o carpeta del disco] | /quitar (/uninstall) | /continuar (tras reiniciar)
. (Join-Path $PSScriptRoot 'nox_wsl.ps1')

$seguir = Join-Path $script:Base 'seguir.json'
$runOnce = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\RunOnce'
$continuar = $false; $quitar = $false; $ruta = ''
foreach ($a in $args) {
  if ($a -match '^[/-]continuar$') { $continuar = $true }
  elseif ($a -match '^(/|-{1,2})(quitar|uninstall)$') { $quitar = $true }
  elseif ($a) { $ruta = [string]$a }
}

function Select-NoxFichero {
  if ($script:Simulando) {    # al simular no se abre ninguna ventana
    Say-Sim 'ventana de elegir fichero'
    if (-not $env:NOX_ELIGE) { Stop-Nox (T 'sin_xex') (T 'no_existe_que') 2 }
    return $env:NOX_ELIGE
  }
  Add-Type -AssemblyName System.Windows.Forms
  $duena = New-Object Windows.Forms.Form -Property @{ TopMost = $true }   # para que no salga detras
  $d = New-Object Windows.Forms.OpenFileDialog
  $d.Title = T 'elige_xex'; $d.Filter = T 'filtro_xex'
  $ok = $d.ShowDialog($duena); $duena.Dispose()
  if ($ok -ne [Windows.Forms.DialogResult]::OK) { Stop-Nox (T 'sin_xex') (T 'no_existe_que') 2 }
  return $d.FileName
}

function Uninstall-Nox {
  # solo, y exactamente, la distribucion NoXblivion (no la de NOX_DISTRO)
  $nombre = 'NoXblivion'
  $hay = $false
  if (Test-NoxWsl) { $hay = @(Get-NoxDistros) -contains $nombre }
  if ($hay) {
    if (-not (Test-NoxArranca $nombre) -or -not (Test-NoxMarca $nombre)) { Stop-Nox (T 'quitar_ajeno') '' }
  } else {
    Say (T 'quitar_nada')
    if (-not (Test-Path -LiteralPath $script:Base)) { return }
  }
  if (-not (Read-NoxSiNo (T 'quitar_pregunta') $false)) { Stop-Nox (T 'cancelado') '' 2 }
  if ($hay) {
    $r = Invoke-NoxWsl @('--unregister', $nombre)
    if ($r.Codigo -ne 0) { Stop-Nox (T 'quitar_mal') (T 'distro_mal_que') }
  }
  if ($script:Simulando) { Say-Sim "Remove-Item (wsl, ubuntu-*.wsl*, *.log, seguir.json) en $script:Base"; Say (T 'quitar_ok') 'Green'; return }
  Remove-ItemProperty -Path $runOnce -Name 'NoXblivionInstaller' -ErrorAction SilentlyContinue
  if (Test-Path -LiteralPath $script:Base) {
    # solo lo que crea el instalador; una carpeta con un disco virtual dentro no se toca
    foreach ($i in @(Get-ChildItem -LiteralPath $script:Base -Force)) {
      if ($i.PSIsContainer -and $i.Name -like 'wsl*') {
        if (-not @(Get-ChildItem -LiteralPath $i.FullName -Recurse -Force -Filter '*.vhdx').Count) { Remove-Item -LiteralPath $i.FullName -Recurse -Force }
      } elseif (-not $i.PSIsContainer -and ($i.Name -like 'ubuntu-*.wsl*' -or @('instalador.log', 'compilacion.log', 'seguir.json') -contains $i.Name)) {
        Remove-Item -LiteralPath $i.FullName -Force
      }
    }
    if (-not @(Get-ChildItem -LiteralPath $script:Base -Force).Count) { Remove-Item -LiteralPath $script:Base -Force }
  }
  $script:Escribe = $false    # no volver a crear la carpeta con el registro
  Write-Host (T 'quitar_ok') -ForegroundColor Green
}

function Request-NoxReinicio([string]$xex, [string]$datos) {
  $valor = Get-NoxRunOnce (Join-Path $PSScriptRoot 'nox_installer.ps1')
  if ($script:Escribe) {
    [void](New-Item -ItemType Directory -Force -Path $script:Base)
    [IO.File]::WriteAllText($seguir, (@{ xex = $xex; datos = $datos } | ConvertTo-Json), (New-Object Text.UTF8Encoding($false)))
  }
  if ($valor) {
    if ($script:Simulando) { Say-Sim "Set-ItemProperty $runOnce NoXblivionInstaller = $valor" }
    else {
      if (-not (Test-Path $runOnce)) { [void](New-Item -Path $runOnce -Force) }
      Set-ItemProperty -Path $runOnce -Name 'NoXblivionInstaller' -Value $valor
    }
    Say (T 'reiniciar') 'Yellow'
  } else { Say (T 'reiniciar_manual') 'Yellow' }
  if (Read-NoxSiNo (T 'reiniciar_ahora') $false) {
    if ($script:Simulando) { Say-Sim 'shutdown.exe /r /t 10' } else { [void](Invoke-Nox (Join-Path $script:SysDir 'shutdown.exe') @('/r', '/t', '10')) }
  } else { Say (T 'reiniciar_luego') }
}

# unica orden que se ejecuta como administrador
function Install-NoxWsl {
  Say (T 'wsl_instalando') 'Cyan'
  if ($script:Simulando) { Say-Sim 'Start-Process -Verb RunAs: wsl.exe --install --no-distribution'; $script:SimWslInstalado = $true; return 0 }
  try { $p = Start-Process -FilePath $script:WslExe -ArgumentList '--install', '--no-distribution' -Verb RunAs -Wait -PassThru }
  catch { Stop-Nox (T 'wsl_fallo' $_.Exception.Message) (T 'wsl_fallo_que') }
  Write-NoxLog "wsl --install -> $($p.ExitCode)"
  if ($p.ExitCode -ne 0 -and $p.ExitCode -ne 3010) { Stop-Nox (T 'wsl_fallo' $p.ExitCode) (T 'wsl_fallo_que') }
  return $p.ExitCode
}

# como root; el usuario por defecto de wsl.conf no vale hasta reiniciar la distro, asi que siempre se llama con -u
$script:GuionDistro = @'
set -e
id nox >/dev/null 2>&1 || useradd -m -s /bin/bash nox
echo 'nox ALL=(ALL) NOPASSWD:ALL' > /etc/sudoers.d/nox.tmp
chmod 0440 /etc/sudoers.d/nox.tmp
visudo -c -f /etc/sudoers.d/nox.tmp
mv -f /etc/sudoers.d/nox.tmp /etc/sudoers.d/nox
printf '[user]\ndefault=nox\n\n[boot]\nsystemd=false\n\n[interop]\nappendWindowsPath=false\n' > /etc/wsl.conf
echo 'APT::Get::Assume-Yes "true";' > /etc/apt/apt.conf.d/90noxblivion
echo NoXblivion > /etc/noxblivion-distro
'@
function Initialize-NoxDistro {
  Say (T 'configurando') 'Cyan'
  $guion = ($script:GuionDistro -replace "`r", '') + "`n"
  $b64 = [Convert]::ToBase64String([Text.Encoding]::ASCII.GetBytes($guion))
  if ($script:Simulando) { Say-Sim ('guion de root:' + "`n" + $guion) }
  $r = Invoke-NoxWsl @('-d', $script:Distro, '-u', 'root', '-e', 'bash', '-c', "echo $b64 | base64 -d | bash")
  if ($r.Codigo -ne 0) { Stop-Nox (T 'configurar_mal') (T 'distro_mal_que') }
}

function New-NoxDistro {
  $dir = Join-Path $script:Base 'wsl'
  if (-not $script:Simulando) { [void](New-Item -ItemType Directory -Force -Path $script:Base) }
  $img = Get-NoxImagen $script:Base
  Say (T 'importando') 'Cyan'
  if (-not $script:Simulando) {
    if ((Test-Path -LiteralPath $dir) -and @(Get-ChildItem -LiteralPath $dir -Force).Count) {
      Rename-Item -LiteralPath $dir -NewName ('wsl.viejo-' + (Get-Date -Format 'yyyyMMdd-HHmmss'))   # restos: se apartan, no se borran
    }
    [void](New-Item -ItemType Directory -Force -Path $dir)
  }
  $r = Invoke-NoxWsl @('--import', $script:Distro, $dir, $img, '--version', '2')
  if ($r.Codigo -ne 0) { Stop-Nox (T 'importar_mal') (T 'importar_mal_que') }
  if ($script:Simulando) { Say-Sim "Remove-Item `"$img`"" } else { Remove-Item -LiteralPath $img -Force -ErrorAction SilentlyContinue }
}

# </dev/null: que apt no se coma la entrada (sudo pide la clave por /dev/tty)
$script:GuionCompila = 'set -o pipefail; cd "$NOX_DIR" && bash ./install.sh "$NOX_XEX" --yes $NOX_DATOS < /dev/null 2>&1 | tee -a "$NOX_LOG"; rc=$?; ' +
  '[ $rc = 0 ] || cp -f "${NOX_TRABAJO:-$HOME/noxblivion}/instalador.log" "$(dirname "$NOX_LOG")/compilacion.log" 2>/dev/null; exit $rc'

function Invoke-NoxBuild($d, [string]$xex, [bool]$conDatos) {
  $quien = @('-d', $d.Nombre)
  if ($d.Tipo -ne 'vieja') { $quien += @('-u', 'nox') }
  $env:NOX_DIR = $script:Raiz; $env:NOX_XEX = $xex; $env:NOX_LOG = $script:Registro
  $env:NOX_DATOS = if ($conDatos) { '--with-data' } else { '' }
  $pasa = 'NOX_DIR/p:NOX_XEX/p:NOX_LOG/p:NOX_DATOS'
  if ($env:WSLENV) { $env:WSLENV = $pasa + ':' + $env:WSLENV } else { $env:WSLENV = $pasa }
  $r = Invoke-NoxWsl ($quien + @('-e', 'sh', '-c', 'test -f "$NOX_XEX" && test -f "$NOX_DIR/install.sh"'))
  if ($r.Codigo -ne 0) { Stop-Nox (T 've_mal') (T 've_mal_que') }
  Say ''
  Say (T 'compilando') 'Cyan'
  if ($script:Simulando) { Say-Sim "NOX_DIR=$env:NOX_DIR NOX_XEX=$env:NOX_XEX NOX_DATOS=$env:NOX_DATOS" }
  $r = Invoke-NoxWsl ($quien + @('-e', 'bash', '-lc', $script:GuionCompila))
  if ($r.Codigo -ne 0) { Stop-Nox (T 'compilar_mal') (T 'compilar_mal_que') }
}

function Send-NoxSd {
  $sd = Join-Path $script:Raiz 'SD_NoXblivion'
  Say ''
  Say (T 'listo' $sd) 'Green'
  if ($script:Simulando) { Say-Sim "explorer.exe `"$sd`"" } else { Start-Process -FilePath 'explorer.exe' -ArgumentList ('"' + $sd + '"') }
  $u = @(Get-NoxUnidades)
  if (-not $u.Count) { Say (T 'sin_unidades'); Say (T 'a_mano'); return }
  Say (T 'unidades')
  foreach ($x in $u) { Say ('  {0}  {1}  {2:N0} GB  {3}' -f $x.Letra, $x.Nombre, ($x.Total / 1GB), $x.Formato) }
  $l = Read-Host (T 'elige_unidad')
  if (-not $l -or -not $l.Trim()) { Say (T 'a_mano'); return }
  $l = $l.Trim().Substring(0, 1).ToUpper() + ':'
  $x = @($u | Where-Object { $_.Letra -eq $l })[0]
  if (-not $x) { Say (T 'unidad_no') 'Yellow'; Say (T 'a_mano'); return }
  if (@('FAT32', 'exFAT') -notcontains $x.Formato) { Say (T 'unidad_formato' $x.Letra) 'Yellow'; Say (T 'a_mano'); return }
  if (-not $script:Simulando) {
    $falta = Get-NoxFalta $sd ($x.Letra + '\')
    if ($falta -gt $x.Libre) { Say (T 'unidad_sitio' $x.Letra ([math]::Ceiling($falta / 1GB)) ([math]::Floor($x.Libre / 1GB))) 'Yellow'; Say (T 'a_mano'); return }
  }
  if (-not (Read-NoxSiNo (T 'confirma_copia' $x.Letra $x.Nombre ([math]::Round($x.Total / 1GB))) $false)) { Say (T 'a_mano'); return }
  Say (T 'copiando') 'Cyan'
  $c = Copy-NoxSd $sd ($x.Letra + '\')
  if ($c -ge 8) { Stop-Nox (T 'copia_mal' $c) (T 'copia_mal_que') }
  Say (T 'copia_ok') 'Green'
}

Invoke-NoxPrincipal {
  $version = ([regex]::Match([IO.File]::ReadAllText((Join-Path $script:Raiz 'latest.txt')), '(?m)^version=([0-9.]+)')).Groups[1].Value
  Say (T 'titulo' $version) 'Cyan'
  Write-NoxLog "windows $([Environment]::OSVersion.Version) ps $($PSVersionTable.PSVersion) carpeta $script:Raiz"
  if ($quitar) { Uninstall-Nox; return }

  # ---- 1. default.xex
  $datos = ''   # '' sin preguntar, 'si' o 'no'
  $origen = $ruta
  if ($continuar -and (Test-Path -LiteralPath $seguir)) {
    $g = [IO.File]::ReadAllText($seguir) | ConvertFrom-Json
    $origen = [string]$g.xex; $datos = [string]$g.datos
  }
  # una ruta que no existe (cmd corta por "&", o el xex guardado ya no esta) no es un error: se elige en la ventana
  if ($origen -and -not (Find-NoxXex $origen)) { Say (T 'elige_otro' (ConvertTo-NoxRuta $origen)) 'Yellow'; $origen = '' }
  if (-not $origen) { $origen = Select-NoxFichero }
  $xex = Resolve-NoxXex $origen
  foreach ($p in @($xex, $script:Raiz)) { if ($p.StartsWith('\\')) { Stop-Nox (T 'ruta_red' $p) (T 'ruta_red_que') } }
  Say (T 'comprobando')
  if (-not (Test-NoxXex $xex (Join-Path $script:Raiz 'install.sh'))) { Stop-Nox (T 'xex_mal') (T 'xex_mal_que') }
  Say (T 'xex_ok') 'Green'

  # ---- 2. requisitos
  Say (T 'req')
  Test-NoxSistema (Get-NoxSistema)

  $wsl = Test-NoxWsl
  $d = @{ Nombre = $script:Distro; Tipo = 'nueva' }
  if ($wsl) {
    $distros = @(Get-NoxDistros)
    $vieja = $null
    if ($distros -notcontains $script:Distro) { $vieja = Get-NoxDistroVieja }
    $d = Select-NoxDistro $distros $script:Distro $vieja
  }

  # ---- preguntas, todas al principio
  if ($d.Tipo -eq 'vieja' -and -not (Read-NoxSiNo (T 'usar_vieja' $d.Nombre) $true)) { $d = @{ Nombre = $script:Distro; Tipo = 'nueva' } }
  $sdDatos = Join-Path $script:Raiz 'SD_NoXblivion\oblivion\disco1'
  $hayDatos = [bool](Find-NoxDatos (Split-Path -Parent $xex)) -and -not (Test-Path -LiteralPath $sdDatos)
  if ($hayDatos -and -not $datos) { $datos = if (Read-NoxSiNo (T 'pregunta_datos') $true) { 'si' } else { 'no' } }
  $conDatos = $hayDatos -and $datos -eq 'si'

  $gb = 15; if ($d.Tipo -ne 'nueva') { $gb = 4 }
  if ($conDatos) {
    if ([IO.Path]::GetPathRoot($script:Raiz) -eq [IO.Path]::GetPathRoot($script:Base)) { $gb += 6 }
    else { Test-NoxEspacio $script:Raiz 7 }
  }
  Test-NoxEspacio $script:Base $gb

  # ---- 3. WSL
  if (-not $wsl) {
    if ($continuar) { Say (T 'wsl_sigue_mal') 'Yellow'; Say (T 'wsl_sigue_mal_que') }
    if (-not (Read-NoxSiNo (T 'pregunta_wsl') $true)) { Stop-Nox (T 'wsl_cancelado') '' 2 }
    $vmp = if ($script:Simulando) { $script:Sim -notcontains 'reinicio' } else { Test-NoxVmp }
    $rc = Install-NoxWsl
    # si la plataforma de maquina virtual no estaba activa, no vale hasta reiniciar aunque wsl responda
    if ($rc -eq 3010 -or -not $vmp -or -not (Test-NoxWsl)) {
      if ($continuar) { Stop-Nox (T 'wsl_sigue_mal') (T 'wsl_sigue_mal_que') }
      Request-NoxReinicio $xex $datos
      return
    }
    $d = Select-NoxDistro @(Get-NoxDistros) $script:Distro $null
  }
  Say (T 'solo')

  # ---- 4. entorno propio
  if ($d.Tipo -eq 'nueva') { New-NoxDistro; Initialize-NoxDistro }
  elseif ($d.Tipo -eq 'propia') {
    if (-not (Test-NoxArranca $d.Nombre)) { Stop-Nox (T 'distro_mal' $d.Nombre) (T 'distro_mal_que') }
    if (-not (Test-NoxMarca $d.Nombre)) { Initialize-NoxDistro }     # se quedo a medias
  }

  # ---- 5 y 6
  Invoke-NoxBuild $d $xex $conDatos
  if ($script:Escribe) { Remove-Item -LiteralPath $seguir -Force -ErrorAction SilentlyContinue }
  Send-NoxSd
}
# tras reiniciar no hay .bat que haga la pausa
if ($continuar) { [void](Read-Host (T 'pulsa')) }
exit $script:Codigo
