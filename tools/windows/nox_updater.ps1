# NoXblivion: actualizador para Windows. Lo abre NoXblivion-Updater.bat; el trabajo lo hace update.sh.
#   nox_updater.ps1 [default.xex]
. (Join-Path $PSScriptRoot 'nox_wsl.ps1')

$ruta = ''
if ($args.Count) { $ruta = [string]$args[0] }

Invoke-NoxPrincipal {
  Say (T 'titulo_act') 'Cyan'
  if (-not (Test-NoxWsl)) { Stop-Nox (T 'act_sin') (T 'act_sin_que') }
  $distros = @(Get-NoxDistros)
  $quien = @()
  # la misma regla que el instalador: la propia (si se termino de preparar); si no, la de siempre
  if ($distros -contains $script:Distro -and (Test-NoxMarca $script:Distro)) { $quien = @('-d', $script:Distro, '-u', 'nox') }
  elseif ($script:Simulando) { if (-not $distros.Count) { Stop-Nox (T 'act_sin') (T 'act_sin_que') } }
  elseif ((Invoke-Nox $script:WslExe @('-e', 'true') -Capturar).Codigo -ne 0) { Stop-Nox (T 'act_sin') (T 'act_sin_que') }

  $env:NOX_DIR = $script:Raiz
  $pasa = 'NOX_DIR/p'
  $env:NOX_XEX = ''
  if ($ruta) { $env:NOX_XEX = Resolve-NoxXex $ruta; if ($env:NOX_XEX) { $pasa += ':NOX_XEX/p' } }
  if ($env:WSLENV) { $env:WSLENV = $pasa + ':' + $env:WSLENV } else { $env:WSLENV = $pasa }
  $r = Invoke-NoxWsl ($quien + @('-e', 'bash', '-lc', 'cd "$NOX_DIR" && bash ./update.sh ${NOX_XEX:+"$NOX_XEX"}'))
  if ($r.Codigo -ne 0) { Stop-Nox (T 'act_mal') (T 'act_mal_que') }
}
exit $script:Codigo
