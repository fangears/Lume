# Build the application glyph from three rounded panes at native icon sizes.
Add-Type -AssemblyName System.Drawing
function Add-Pane([float]$x,[float]$y,[float]$w,[float]$h,[float]$r,[string]$color) {
    $path = New-Object System.Drawing.Drawing2D.GraphicsPath
    $d = $r * 2
    $path.AddArc($x,$y,$d,$d,180,90)
    $path.AddArc(($x+$w-$d),$y,$d,$d,270,90)
    $path.AddArc(($x+$w-$d),($y+$h-$d),$d,$d,0,90)
    $path.AddArc($x,($y+$h-$d),$d,$d,90,90)
    $path.CloseFigure()
    $brush = [Drawing.SolidBrush]::new([Drawing.ColorTranslator]::FromHtml($color))
    $graphics.FillPath($brush,$path)
    $brush.Dispose()
    $path.Dispose()
}
$sizes = 16,20,24,32,40,48,64,128,256
$stream = [IO.File]::Create((Join-Path $PSScriptRoot '..\src\Lume.ico'))
$out = [IO.BinaryWriter]::new($stream)
$out.Write([uint16]0)
$out.Write([uint16]1)
$out.Write([uint16]$sizes.Length)
$offset = 6 + 16*$sizes.Length
foreach($s in $sizes) {
    $bitmap = [Drawing.Bitmap]::new($s,$s)
    $graphics = [Drawing.Graphics]::FromImage($bitmap)
    $graphics.SmoothingMode = [Drawing.Drawing2D.SmoothingMode]::AntiAlias
    $graphics.ScaleTransform(($s/64),($s/64))
    Add-Pane 1 1 62 62 16 '#87ECD3'
    Add-Pane 13 13 16 38 5 '#132E31'
    Add-Pane 34 13 17 15 5 '#275354'
    Add-Pane 34 33 17 18 5 '#132E31'
    $png = [IO.MemoryStream]::new()
    $bitmap.Save($png,[Drawing.Imaging.ImageFormat]::Png)
    $out.Write([byte]($s%256)); $out.Write([byte]($s%256))
    $out.Write([uint16]0); $out.Write([uint16]1); $out.Write([uint16]32)
    $out.Write([int]$png.Length); $out.Write([int]$offset)
    $position = $stream.Position
    $stream.Position = $offset
    $out.Write($png.ToArray())
    $stream.Position = $position
    $offset += $png.Length
    $graphics.Dispose(); $bitmap.Dispose(); $png.Dispose()
}
$out.Dispose()
