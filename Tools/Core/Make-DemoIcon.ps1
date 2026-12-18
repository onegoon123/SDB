# Build the Windows application icon at native small and large sizes.
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing
$base = Join-Path $PSScriptRoot '../../Game/Build/Windows'
$null = New-Item -ItemType Directory -Force -Path $base
$icons = foreach ($size in 16,24,32,48,64,128,256) {
    $bitmap = [Drawing.Bitmap]::new($size,$size)
    $g = [Drawing.Graphics]::FromImage($bitmap)
    $g.SmoothingMode = [Drawing.Drawing2D.SmoothingMode]::AntiAlias
    $g.ScaleTransform($size/256,$size/256)
    $ink = [Drawing.SolidBrush]::new([Drawing.Color]::FromArgb(12,25,40))
    $mint = [Drawing.SolidBrush]::new([Drawing.Color]::FromArgb(105,244,189))
    $sun = [Drawing.SolidBrush]::new([Drawing.Color]::FromArgb(255,170,75))
    $g.FillEllipse($ink,0,0,256,256)
    $g.FillEllipse($sun,107,41,42,42)
    $g.FillPolygon($mint,[Drawing.Point[]]@(
        [Drawing.Point]::new(56,72),[Drawing.Point]::new(91,61),
        [Drawing.Point]::new(91,130),[Drawing.Point]::new(165,106),
        [Drawing.Point]::new(165,72),[Drawing.Point]::new(200,61),
        [Drawing.Point]::new(200,184),[Drawing.Point]::new(165,195),
        [Drawing.Point]::new(165,139),[Drawing.Point]::new(91,163),
        [Drawing.Point]::new(91,195),[Drawing.Point]::new(56,206)))
    $bytes = [IO.MemoryStream]::new()
    $bitmap.Save($bytes,[Drawing.Imaging.ImageFormat]::Png)
    [pscustomobject]@{Size=$size; Data=$bytes.ToArray()}
    foreach ($resource in $bytes,$sun,$mint,$ink,$g,$bitmap) { $resource.Dispose() }
}
$stream = [IO.BinaryWriter]::new([IO.File]::Create((Join-Path $base 'Application.ico')))
try {
    $stream.Write([uint16]0)
    $stream.Write([uint16]1)
    $stream.Write([uint16]$icons.Count)
    $offset = 6 + 16*$icons.Count
    foreach ($item in $icons) {
        $stream.Write([byte]($item.Size%256))
        $stream.Write([byte]($item.Size%256))
        $stream.Write([uint16]0)
        $stream.Write([uint16]1)
        $stream.Write([uint16]32)
        $stream.Write([int]$item.Data.Length)
        $stream.Write([int]$offset)
        $offset += $item.Data.Length
    }
    foreach ($item in $icons) { $stream.Write([byte[]]$item.Data) }
} finally { $stream.Dispose() }
