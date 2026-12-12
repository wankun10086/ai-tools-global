function New-DemoFrameLogo([string] $Path, [int] $Size) {
    $image = [Drawing.Bitmap]::new($Size, $Size)
    $canvas = [Drawing.Graphics]::FromImage($image)
    $tile = [Drawing.Drawing2D.GraphicsPath]::new()
    $frame = [Drawing.Drawing2D.GraphicsPath]::new()
    $fill = [Drawing.SolidBrush]::new([Drawing.Color]::FromArgb(102, 65, 221))
    $outline = [Drawing.Pen]::new([Drawing.Color]::White, 5.0)
    try {
        $canvas.Clear([Drawing.Color]::Transparent)
        $canvas.SmoothingMode = [Drawing.Drawing2D.SmoothingMode]::AntiAlias
        $canvas.ScaleTransform(($Size / 100.0), ($Size / 100.0))
        $tile.AddArc(1, 1, 42, 42, 180, 90)
        $tile.AddArc(57, 1, 42, 42, 270, 90)
        $tile.AddArc(57, 57, 42, 42, 0, 90)
        $tile.AddArc(1, 57, 42, 42, 90, 90)
        $tile.CloseFigure()
        $canvas.FillPath($fill, $tile)
        $frame.AddArc(17, 24, 18, 18, 180, 90)
        $frame.AddArc(65, 24, 18, 18, 270, 90)
        $frame.AddArc(65, 58, 18, 18, 0, 90)
        $frame.AddArc(17, 58, 18, 18, 90, 90)
        $frame.CloseFigure()
        $canvas.DrawPath($outline, $frame)
        $canvas.FillPolygon([Drawing.Brushes]::White, [Drawing.Point[]]@(
            [Drawing.Point]::new(42, 36), [Drawing.Point]::new(65, 50), [Drawing.Point]::new(42, 64)
        ))
        $image.Save($Path, [Drawing.Imaging.ImageFormat]::Png)
    } finally {
        $outline.Dispose()
        $fill.Dispose()
        $frame.Dispose()
        $tile.Dispose()
        $canvas.Dispose()
        $image.Dispose()
    }
}
