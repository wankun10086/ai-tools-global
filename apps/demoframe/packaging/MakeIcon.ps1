$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing
. (Join-Path $PSScriptRoot 'Logo.ps1')
$sizes = @(16, 24, 32, 48, 64, 128, 256)
$images = [Collections.Generic.List[byte[]]]::new()
$temp = [IO.Path]::GetTempFileName()
try {
    foreach ($n in $sizes) {
        New-DemoFrameLogo $temp $n
        $images.Add([IO.File]::ReadAllBytes($temp))
    }
} finally { Remove-Item -LiteralPath $temp -Force }
$stream = [IO.BinaryWriter]::new([IO.File]::Create((Join-Path $PSScriptRoot '..\src\DemoFrame.ico')))
try {
    $stream.Write([uint16]0)
    $stream.Write([uint16]1)
    $stream.Write([uint16]$images.Count)
    $offset = 6 + 16 * $images.Count
    for ($i=0; $i -lt $images.Count; $i++) {
        $dimension = [byte]($sizes[$i] % 256)
        $stream.Write($dimension)
        $stream.Write($dimension)
        $stream.Write([uint16]0)
        $stream.Write([uint16]1)
        $stream.Write([uint16]32)
        $stream.Write([int]$images[$i].Length)
        $stream.Write([int]$offset)
        $offset += $images[$i].Length
    }
    foreach ($bytes in $images) { $stream.Write($bytes) }
} finally { $stream.Dispose() }
