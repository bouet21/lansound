$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $MyInvocation.MyCommand.Path
Set-Location $root

$csc = "C:\Windows\Microsoft.NET\Framework64\v4.0.30319\csc.exe"
if (-not (Test-Path $csc)) {
    throw "No se encontro csc.exe en $csc"
}

# Generate crisp PNG-based ICO file (64x64) for LANsound.exe
Add-Type -AssemblyName System.Drawing
$icoPath = Join-Path $root "LANsound.ico"
$size = 64
$bmp = New-Object System.Drawing.Bitmap($size, $size)
$g = [System.Drawing.Graphics]::FromImage($bmp)
$g.SmoothingMode = [System.Drawing.Drawing2D.SmoothingMode]::AntiAlias
$g.Clear([System.Drawing.Color]::Transparent)

$rect = New-Object System.Drawing.RectangleF(3, 3, 58, 58)
$bg = New-Object System.Drawing.Drawing2D.LinearGradientBrush(
    $rect,
    [System.Drawing.Color]::FromArgb(59, 130, 246),
    [System.Drawing.Color]::FromArgb(29, 78, 216),
    45.0)
$g.FillEllipse($bg, $rect)

$white = [System.Drawing.Brushes]::White
$pts = [System.Drawing.PointF[]]@(
    (New-Object System.Drawing.PointF(12, 25)),
    (New-Object System.Drawing.PointF(19, 25)),
    (New-Object System.Drawing.PointF(28, 17)),
    (New-Object System.Drawing.PointF(28, 47)),
    (New-Object System.Drawing.PointF(19, 39)),
    (New-Object System.Drawing.PointF(12, 39))
)
$g.FillPolygon($white, $pts)

$pen = New-Object System.Drawing.Pen([System.Drawing.Color]::White, 4.0)
$pen.StartCap = [System.Drawing.Drawing2D.LineCap]::Round
$pen.EndCap = [System.Drawing.Drawing2D.LineCap]::Round
$g.DrawArc($pen, 24, 21, 22, 22, -48, 96)
$g.DrawArc($pen, 16, 13, 38, 38, -52, 104)

$pngStream = New-Object System.IO.MemoryStream
$bmp.Save($pngStream, [System.Drawing.Imaging.ImageFormat]::Png)
$pngBytes = $pngStream.ToArray()

# Write valid ICO wrapping PNG image
$icoStream = [System.IO.File]::Create($icoPath)
$bw = New-Object System.IO.BinaryWriter($icoStream)
$bw.Write([UInt16]0)            # Reserved
$bw.Write([UInt16]1)            # Type: Icon
$bw.Write([UInt16]1)            # Count: 1
$bw.Write([Byte]$size)          # Width
$bw.Write([Byte]$size)          # Height
$bw.Write([Byte]0)              # ColorCount
$bw.Write([Byte]0)              # Reserved
$bw.Write([UInt16]1)            # Planes
$bw.Write([UInt16]32)           # BitCount
$bw.Write([UInt32]$pngBytes.Length)
$bw.Write([UInt32]22)           # Offset to PNG data
$bw.Write($pngBytes)
$bw.Close()
$icoStream.Close()
$pen.Dispose(); $bg.Dispose(); $g.Dispose(); $bmp.Dispose(); $pngStream.Dispose()

$outExe = Join-Path $root "LANsound.exe"
$manifestPath = Join-Path $root "app.manifest"
$sources = Get-ChildItem (Join-Path $root "src") -Filter "*.cs" | ForEach-Object { $_.FullName }

Write-Host "Compilando LANsound.exe..." -ForegroundColor Cyan
$cscArgs = @(
    "/nologo",
    "/target:winexe",
    "/optimize+",
    "/unsafe",
    "/platform:anycpu",
    "/win32icon:$icoPath",
    "/win32manifest:$manifestPath",
    "/out:$outExe",
    "/reference:System.dll",
    "/reference:System.Core.dll",
    "/reference:System.Drawing.dll",
    "/reference:System.Windows.Forms.dll"
) + $sources

& $csc @cscArgs

if ($LASTEXITCODE -ne 0) {
    throw "Error de compilacion (codigo $LASTEXITCODE)"
}

$info = Get-Item $outExe
Write-Host ("Compilado correctamente: {0} ({1:N1} KB)" -f $info.FullName, ($info.Length / 1KB)) -ForegroundColor Green
