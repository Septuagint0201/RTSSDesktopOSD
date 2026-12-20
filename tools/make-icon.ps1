# Regenerates res\app.ico: a dark rounded tile with an orange frame-time line.
# Multi-size, PNG-compressed entries (supported by Windows Vista and later).
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing
$dest = Join-Path $PSScriptRoot '..\res\app.ico'

function New-IconPng([int] $s) {
    $bmp = New-Object System.Drawing.Bitmap $s, $s, ([System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.SmoothingMode = [System.Drawing.Drawing2D.SmoothingMode]::AntiAlias
    $g.Clear([System.Drawing.Color]::Transparent)

    $w = [single]($s - 1); $d = [single]([Math]::Max(2, $s * 0.36))
    $path = New-Object System.Drawing.Drawing2D.GraphicsPath
    $path.AddArc(0, 0, $d, $d, 180, 90)
    $path.AddArc($w - $d, 0, $d, $d, 270, 90)
    $path.AddArc($w - $d, $w - $d, $d, $d, 0, 90)
    $path.AddArc(0, $w - $d, $d, $d, 90, 90)
    $path.CloseFigure()
    $g.FillPath((New-Object System.Drawing.SolidBrush ([System.Drawing.Color]::FromArgb(255, 24, 26, 31))), $path)

    if ($s -ge 32) {
        # two "OSD text" bars
        $bar = New-Object System.Drawing.SolidBrush ([System.Drawing.Color]::FromArgb(220, 235, 235, 235))
        $bh = [single]([Math]::Max(2, $s * 0.075))
        $g.FillRectangle($bar, [single]($s * 0.17), [single]($s * 0.20), [single]($s * 0.30), $bh)
        $g.FillRectangle($bar, [single]($s * 0.53), [single]($s * 0.20), [single]($s * 0.30), $bh)
    }
    $penWidth = [single][Math]::Max(1.6, $s / 10.0)
    $pen = New-Object System.Drawing.Pen ([System.Drawing.Color]::FromArgb(255, 255, 128, 0)), $penWidth
    $pen.LineJoin = [System.Drawing.Drawing2D.LineJoin]::Round
    $pen.StartCap = [System.Drawing.Drawing2D.LineCap]::Round
    $pen.EndCap = [System.Drawing.Drawing2D.LineCap]::Round
    $coords = @(@(0.15, 0.70), @(0.33, 0.66), @(0.45, 0.74), @(0.57, 0.40), @(0.69, 0.62), @(0.85, 0.56))
    $pts = foreach ($c in $coords) { New-Object System.Drawing.PointF ([single]($c[0] * $s)), ([single]($c[1] * $s)) }
    $g.DrawLines($pen, [System.Drawing.PointF[]] $pts)
    $g.Dispose()

    $ms = New-Object System.IO.MemoryStream
    $bmp.Save($ms, [System.Drawing.Imaging.ImageFormat]::Png)
    $bmp.Dispose()
    return , $ms.ToArray()
}

$sizes = 16, 20, 24, 32, 40, 48, 64, 256
$images = foreach ($s in $sizes) { [pscustomobject]@{ Size = $s; Data = (New-IconPng $s) } }

$out = New-Object System.IO.MemoryStream
$bw = New-Object System.IO.BinaryWriter $out
$bw.Write([uint16]0); $bw.Write([uint16]1); $bw.Write([uint16]$images.Count)
$offset = 6 + 16 * $images.Count
foreach ($img in $images) {
    $dim = if ($img.Size -ge 256) { 0 } else { $img.Size }
    $bw.Write([byte]$dim); $bw.Write([byte]$dim); $bw.Write([byte]0); $bw.Write([byte]0)
    $bw.Write([uint16]1); $bw.Write([uint16]32)
    $bw.Write([uint32]$img.Data.Length); $bw.Write([uint32]$offset)
    $offset += $img.Data.Length
}
foreach ($img in $images) { $bw.Write([byte[]]$img.Data) }
$bw.Flush()
[System.IO.File]::WriteAllBytes([System.IO.Path]::GetFullPath($dest), $out.ToArray())
"Wrote $dest ($($out.Length) bytes)"
