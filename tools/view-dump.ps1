# Renders one OSD frame with "RTSSDesktopOSD.exe --dump" and converts it to a PNG composited
# over a checkerboard, so transparency and text effects can be inspected.
param(
    [string] $Exe = (Join-Path $PSScriptRoot '..\build\Release\RTSSDesktopOSD.exe'),
    [string] $Out = (Join-Path $env:TEMP 'rtss-osd-frame.png'),
    [int] $Zoom = 2
)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing

$raw = [System.IO.Path]::ChangeExtension($Out, '.bgra')
$p = Start-Process -FilePath $Exe -ArgumentList '--dump', "`"$raw`"" -PassThru -Wait
if ($p.ExitCode -ne 0 -or -not (Test-Path $raw)) { throw "dump failed (exit $($p.ExitCode))" }

$bytes = [System.IO.File]::ReadAllBytes($raw)
$w = [BitConverter]::ToInt32($bytes, 0); $h = [BitConverter]::ToInt32($bytes, 4)
$frame = New-Object System.Drawing.Bitmap $w, $h, ([System.Drawing.Imaging.PixelFormat]::Format32bppPArgb)
$data = $frame.LockBits((New-Object System.Drawing.Rectangle 0, 0, $w, $h), 'WriteOnly', $frame.PixelFormat)
for ($y = 0; $y -lt $h; $y++) {
    [System.Runtime.InteropServices.Marshal]::Copy($bytes, 8 + $y * $w * 4, [IntPtr]($data.Scan0.ToInt64() + $y * $data.Stride), $w * 4)
}
$frame.UnlockBits($data)

$view = New-Object System.Drawing.Bitmap ($w * $Zoom), ($h * $Zoom)
$g = [System.Drawing.Graphics]::FromImage($view)
$c1 = New-Object System.Drawing.SolidBrush ([System.Drawing.Color]::FromArgb(255, 70, 110, 150))
$c2 = New-Object System.Drawing.SolidBrush ([System.Drawing.Color]::FromArgb(255, 200, 205, 210))
$cell = 8 * $Zoom
for ($y = 0; $y -lt $h * $Zoom; $y += $cell) {
    for ($x = 0; $x -lt $w * $Zoom; $x += $cell) {
        $g.FillRectangle($(if ((($x + $y) / $cell) % 2) { $c1 } else { $c2 }), $x, $y, $cell, $cell)
    }
}
$g.InterpolationMode = [System.Drawing.Drawing2D.InterpolationMode]::NearestNeighbor
$g.PixelOffsetMode = [System.Drawing.Drawing2D.PixelOffsetMode]::Half
$g.DrawImage($frame, 0, 0, $w * $Zoom, $h * $Zoom)
$g.Dispose()
$view.Save($Out)
"Frame ${w}x${h} -> $Out"
