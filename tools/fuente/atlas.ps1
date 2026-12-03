# Genera los pixeles de las letras de la ventana de configuracion (fuente Ubuntu, licencia UFL). Uso: atlas.ps1 <carpeta con ttf> <salida.txt>
param($dir, $out)
Add-Type -AssemblyName System.Drawing
$w = New-Object System.IO.StreamWriter($out)
$defs = @(@("Ubuntu-R.ttf", 23), @("Ubuntu-B.ttf", 23), @("Ubuntu-B.ttf", 42))
foreach ($d in $defs) {
  $pfc = New-Object System.Drawing.Text.PrivateFontCollection
  $pfc.AddFontFile((Join-Path $dir $d[0])); $fam = $pfc.Families[0]; $px = $d[1]
  $style = [System.Drawing.FontStyle]::Regular
  if (-not $fam.IsStyleAvailable($style)) { $style = [System.Drawing.FontStyle]::Bold }
  $font = New-Object System.Drawing.Font($fam, $px, $style, [System.Drawing.GraphicsUnit]::Pixel)
  $asc = [int][math]::Round($px * $fam.GetCellAscent($style) / $fam.GetEmHeight($style))
  $fmt = [System.Drawing.StringFormat]::GenericTypographic.Clone(); $fmt.FormatFlags = $fmt.FormatFlags -bor [System.Drawing.StringFormatFlags]::MeasureTrailingSpaces
  $w.WriteLine("F $($d[0]) $px $asc")
  $codes = @(32..126) + @(161..255) + @(0x25C4, 0x25BA, 0x2014)
  foreach ($c in $codes) {
    $bmp = New-Object System.Drawing.Bitmap(80, 80, [System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $g = [System.Drawing.Graphics]::FromImage($bmp); $g.Clear([System.Drawing.Color]::Black)
    $g.TextRenderingHint = [System.Drawing.Text.TextRenderingHint]::AntiAliasGridFit
    $s = [string][char]$c
    $adv = [int][math]::Round($g.MeasureString($s, $font, 500, $fmt).Width)
    $g.DrawString($s, $font, [System.Drawing.Brushes]::White, 12, 8, $fmt); $g.Dispose()
    $rect = New-Object System.Drawing.Rectangle(0, 0, 80, 80)
    $bd = $bmp.LockBits($rect, [System.Drawing.Imaging.ImageLockMode]::ReadOnly, [System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $buf = New-Object byte[] (80 * 80 * 4); [System.Runtime.InteropServices.Marshal]::Copy($bd.Scan0, $buf, 0, $buf.Length); $bmp.UnlockBits($bd); $bmp.Dispose()
    $a = New-Object byte[] 6400; for ($i = 0; $i -lt 6400; $i++) { $a[$i] = $buf[4 * $i + 1] }
    $w.WriteLine("G $c $adv " + [Convert]::ToBase64String($a))
  }
}
$w.Close()
