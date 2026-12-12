# Package DemoFrame for Windows

Run these examples from the repository root in Windows PowerShell 5.1 or PowerShell 7. Start with a tested x64 Release build. The script reads the project version from CMake and packages an existing executable. It does not compile, sign, install or publish software.

## Portable ZIP

```powershell
.\apps\demoframe\packaging\Package.ps1
```

The default input is `apps\demoframe\build\DemoFrame.exe`. The default output is `apps\demoframe\dist`. For a multi-configuration build, pass the actual Release path.

```powershell
.\apps\demoframe\packaging\Package.ps1 -Exe .\apps\demoframe\build\Release\DemoFrame.exe -Output .\apps\demoframe\dist
```

The ZIP contains only `DemoFrame.exe`, [QuickStart.txt](../../../docs/demoframe/QuickStart.txt) and [Privacy.txt](../../../docs/demoframe/Privacy.txt). It has no installer. Extract all three files together.

Verify the ZIP against a trusted copy of `SHA256SUMS.txt`. A matching hash confirms that the bytes match the checksum. It cannot establish who published the files.

```powershell
$dist = '.\apps\demoframe\dist'
foreach ($line in Get-Content -LiteralPath (Join-Path $dist 'SHA256SUMS.txt')) {
    $expected, $file = $line -split '  ', 2
    $actual = Get-FileHash -Algorithm SHA256 -LiteralPath (Join-Path $dist $file)
    if ($actual.Hash -ne $expected) { throw "Checksum mismatch for $file" }
    Write-Output "Verified $file"
}
```

## Optional MSIX for release engineering

```powershell
.\apps\demoframe\packaging\Package.ps1 -Msix -Identity 'Example.DemoFrame' -Publisher 'CN=Example Studio'
```

Install the Windows 11 SDK for `MakeAppx.exe`. The script searches `PATH` first and then the standard x64 SDK tools directory. It draws the 44, 50 and 150 pixel PNG assets locally and writes a Windows 11 x64 [full-trust desktop manifest](https://learn.microsoft.com/en-us/windows/msix/desktop/desktop-to-uwp-manual-conversion).

For application release `0.1.0`, the output includes `DemoFrame-0.1.0-win-x64.zip` and `SHA256SUMS.txt`. The switch adds `DemoFrame-0.1.0-win-x64.unsigned.msix`. The MSIX version is `1.1.0.0`. The script adds one to the application major version and leaves the revision at zero to follow [Windows package numbering](https://learn.microsoft.com/en-us/windows/apps/publish/publish-your-app/app-package-requirements?pivots=store-installer-msix).

The MSIX is an intermediate file for later signing. The preview identity and publisher are placeholders. For release, use the assigned package identity and exact publisher subject. The script preserves the specified publisher and never appends the [test-only unsigned identity marker](https://learn.microsoft.com/en-us/windows/msix/package/unsigned-package). Signing changes the file hash. Generate a fresh checksum for any signed artifact before sharing it.

## Before handing off a build

Use a dedicated output folder. Each run replaces same-named artifacts and lists only the current run in `SHA256SUMS.txt`. An older MSIX can remain in the folder after a ZIP-only run.

1. Check the hashes and inspect the three ZIP entries.
2. Extract to a fresh folder on Windows 11 x64. Launch as a standard user and follow the quick start with invented data.
3. Inspect the saved draft and both video layouts. Verify the solid mask covers the test text before, during and after zoom.
4. Share only verified artifacts through the approved test channel. Never include draft folders, signing keys, build logs or private samples.
