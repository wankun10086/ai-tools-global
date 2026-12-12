[CmdletBinding()]
param(
    [string] $Exe = (Join-Path $PSScriptRoot '..\build\DemoFrame.exe'),
    [string] $Output = (Join-Path $PSScriptRoot '..\dist'),
    [switch] $Msix,
    [ValidateNotNullOrEmpty()]
    [string] $Publisher = 'CN=DemoFrame Preview',
    [ValidatePattern('^[A-Za-z0-9.-]{3,50}$')]
    [string] $Identity = 'DemoFrame.Preview'
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

function Find-DemoFramePackager {
    $tool = Get-Command MakeAppx.exe -CommandType Application -ErrorAction SilentlyContinue
    if ($tool) { return $tool.Source }
    $sdkBin = Join-Path ([Environment]::GetFolderPath('ProgramFilesX86')) 'Windows Kits\10\bin'
    if (Test-Path -LiteralPath $sdkBin -PathType Container) {
        $versions = Get-ChildItem -LiteralPath $sdkBin -Directory |
            Where-Object { $_.Name -match '^\d+\.\d+\.\d+\.\d+$' } |
            Sort-Object { [version]$_.Name } -Descending
        foreach ($version in $versions) {
            $candidate = Join-Path $version.FullName 'x64\MakeAppx.exe'
            if (Test-Path -LiteralPath $candidate -PathType Leaf) { return $candidate }
        }
    }
    throw 'MSIX packaging needs MakeAppx.exe from the Windows 11 SDK on PATH or in Windows Kits.'
}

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

function New-DemoFrameMsix([string] $Folder, [string] $PackagePath, [string] $Tool) {
    Add-Type -AssemblyName System.Drawing
    $assets = [IO.Directory]::CreateDirectory((Join-Path $Folder 'Assets'))
    New-DemoFrameLogo (Join-Path $assets.FullName 'Square44x44Logo.png') 44
    New-DemoFrameLogo (Join-Path $assets.FullName 'Square150x150Logo.png') 150
    New-DemoFrameLogo (Join-Path $assets.FullName 'StoreLogo.png') 50
    $publisherXml = [Security.SecurityElement]::Escape($Publisher)
    # Windows requires a nonzero first field. Keep the fourth field for the Store.
    $appVersion = [version]$release
    $packageVersion = [version]::new(($appVersion.Major + 1), $appVersion.Minor, $appVersion.Build, 0)
    $manifest = @"
<?xml version="1.0" encoding="utf-8"?>
<Package xmlns="http://schemas.microsoft.com/appx/manifest/foundation/windows10"
         xmlns:uap="http://schemas.microsoft.com/appx/manifest/uap/windows10"
         xmlns:uap10="http://schemas.microsoft.com/appx/manifest/uap/windows10/10"
         xmlns:rescap="http://schemas.microsoft.com/appx/manifest/foundation/windows10/restrictedcapabilities"
         IgnorableNamespaces="uap uap10 rescap">
  <Identity Name="$Identity" Publisher="$publisherXml" Version="$packageVersion" ProcessorArchitecture="x64" />
  <Properties>
    <DisplayName>DemoFrame</DisplayName>
    <PublisherDisplayName>DemoFrame</PublisherDisplayName>
    <Logo>Assets\StoreLogo.png</Logo>
  </Properties>
  <Dependencies>
    <TargetDeviceFamily Name="Windows.Desktop" MinVersion="10.0.22000.0" MaxVersionTested="10.0.26100.0" />
  </Dependencies>
  <Resources><Resource Language="en-US" /></Resources>
  <Applications>
    <Application Id="DemoFrame" Executable="DemoFrame.exe"
                 uap10:RuntimeBehavior="packagedClassicApp" uap10:TrustLevel="mediumIL">
      <uap:VisualElements DisplayName="DemoFrame" Description="Record and frame a Windows demo with local privacy masks."
                          Square44x44Logo="Assets\Square44x44Logo.png"
                          Square150x150Logo="Assets\Square150x150Logo.png" BackgroundColor="transparent" />
    </Application>
  </Applications>
  <Capabilities><rescap:Capability Name="runFullTrust" /></Capabilities>
</Package>
"@
    [IO.File]::WriteAllText((Join-Path $Folder 'AppxManifest.xml'), $manifest, [Text.UTF8Encoding]::new($false))
    & $Tool pack /d $Folder /p $PackagePath /h SHA256
    if ($LASTEXITCODE -ne 0 -or !(Test-Path -LiteralPath $PackagePath -PathType Leaf)) {
        throw "MakeAppx failed with exit code $LASTEXITCODE."
    }
}

$exeFile = Get-Item -LiteralPath $Exe
if ($exeFile.PSIsContainer) { throw 'Pass the path to the built x64 DemoFrame.exe.' }
$reader = [IO.BinaryReader]::new([IO.File]::OpenRead($exeFile.FullName))
try {
    if ($reader.ReadUInt16() -ne 0x5A4D) { throw 'Expected a Windows executable.' }
    $reader.BaseStream.Position = 0x3C
    $reader.BaseStream.Position = $reader.ReadUInt32()
    if ($reader.ReadUInt32() -ne 0x4550 -or $reader.ReadUInt16() -ne 0x8664) {
        throw 'Expected an x64 Windows executable.'
    }
} finally {
    $reader.Dispose()
}

$docs = (Resolve-Path -LiteralPath (Join-Path $PSScriptRoot '..\..\..\docs\demoframe')).ProviderPath
$cmake = Get-Content -LiteralPath (Join-Path $PSScriptRoot '..\CMakeLists.txt') -Raw
if (!($cmake -match 'project\(\s*DemoFrame\s+VERSION\s+(\d+\.\d+\.\d+)\s')) {
    throw 'Missing DemoFrame project version in CMakeLists.txt.'
}
$release = $Matches[1]
$prefix = "DemoFrame-$release-win-x64"
if ($Msix) { $packager = Find-DemoFramePackager }
$outputPath = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Output)
$destination = [IO.Directory]::CreateDirectory($outputPath)
$stageName = '.demoframe-' + [Guid]::NewGuid().ToString('N')
$stage = Join-Path $destination.FullName $stageName
$null = New-Item -ItemType Directory -Path $stage
try {
    $payload = [IO.Directory]::CreateDirectory((Join-Path $stage 'payload')).FullName
    [IO.File]::Copy($exeFile.FullName, (Join-Path $payload 'DemoFrame.exe'))
    foreach ($doc in 'QuickStart.txt', 'Privacy.txt') {
        [IO.File]::Copy((Join-Path $docs $doc), (Join-Path $payload $doc))
    }

    # Only the allowlisted files above enter the portable archive.
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $files = @("$prefix.zip")
    [IO.Compression.ZipFile]::CreateFromDirectory($payload, (Join-Path $stage $files[0]))
    if ($Msix) {
        $files += "$prefix.unsigned.msix"
        New-DemoFrameMsix $payload (Join-Path $stage $files[1]) $packager
    }

    $sums = foreach ($name in $files) {
        $hash = Get-FileHash -Algorithm SHA256 -LiteralPath (Join-Path $stage $name)
        $hash.Hash.ToLowerInvariant() + '  ' + $name
    }
    [IO.File]::WriteAllLines((Join-Path $stage 'SHA256SUMS.txt'), [string[]]$sums, [Text.Encoding]::ASCII)
    foreach ($name in ($files + 'SHA256SUMS.txt')) {
        $target = Join-Path $destination.FullName $name
        [IO.File]::Copy((Join-Path $stage $name), $target, $true)
        Write-Output $target
    }
} finally {
    # Never recurse into the output folder or a redirected staging directory.
    $created = Get-Item -LiteralPath $stage -Force
    if ($created.FullName -ne [IO.Path]::GetFullPath($stage) -or $created.Name -ne $stageName -or
        ($created.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
        throw "Unexpected staging directory. Inspect $stage before cleanup."
    }
    Remove-Item -LiteralPath $created.FullName -Recurse -Force
}
