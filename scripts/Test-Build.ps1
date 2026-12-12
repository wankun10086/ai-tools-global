#requires -Version 7.0
# Exercise the real script against a disposable checkout and a local bare remote.
$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $false

function Invoke-TestGit {
    $lines = & git @args
    if ($LASTEXITCODE -ne 0) { throw "Fixture git $($args[0]) failed" }
    $lines
}

function Assert-Pending([int] $Count) {
    $status = & ./scripts/Build.ps1 -Status 6>&1
    if ("$status" -notlike "* $Count/2 pending") { throw "Unexpected status: $status" }
}

function Assert-Rejected([string] $Pattern) {
    try { & ./scripts/Build.ps1 -Message 'Fixture build' 2>$null }
    catch {
        if ($_.Exception.Message -notmatch $Pattern) { throw }
        return
    }
    throw "Expected rejection: $Pattern"
}

$temp = [IO.Path]::GetFullPath([IO.Path]::GetTempPath())
$name = 'build-pair-test-' + [guid]::NewGuid().ToString('N')
$root = Join-Path $temp $name
$repo = New-Item -ItemType Directory -Path (Join-Path $root 'checkout')
Push-Location $repo.FullName
try {
    Invoke-TestGit init -q -b main
    Invoke-TestGit config user.name 'Build Fixture'
    Invoke-TestGit config user.email 'fixture@example.test'
    Invoke-TestGit config commit.gpgsign false
    Invoke-TestGit config core.autocrlf input
    Invoke-TestGit remote add origin ../mirror.git
    $null = New-Item -ItemType Directory scripts
    Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'Build.ps1') -Destination scripts
    @'
@{
    Origin = '../mirror.git'
    Steps = @(
        @{ Name = 'Fixture'; Program = 'git'; Arguments = @('diff','--cached','--quiet','--','broken') }
    )
}
'@ | Set-Content -LiteralPath scripts/BuildPlan.psd1
    Invoke-TestGit add scripts
    Invoke-TestGit commit -qm 'Fixture'
    Assert-Pending 0
    Set-Content -LiteralPath BUILD_LOG.md -Value '# Builds'
    Invoke-TestGit add BUILD_LOG.md
    Set-Content -LiteralPath fixture.key -Value 'placeholder'
    Invoke-TestGit add fixture.key
    Assert-Rejected 'Remove secrets'
    Invoke-TestGit mv fixture.key reviewed.txt
    & ./scripts/Build.ps1 -Message 'First'
    Assert-Pending 1
    Invoke-TestGit switch -q -c feature/test
    Assert-Pending 0
    Invoke-TestGit switch -q main
    Assert-Pending 1

    Set-Content -LiteralPath broken -Value 'fixture'
    Assert-Rejected 'stage only'
    Invoke-TestGit add broken
    Assert-Rejected 'Fixture failed'
    Assert-Pending 1
    if (!(Select-String -LiteralPath BUG_LOG.md -SimpleMatch 'OPEN | Fixture')) { throw 'Failure not logged' }
    Invoke-TestGit mv broken resolved
    Invoke-TestGit add BUG_LOG.md

    # The remote is deliberately absent until retry. Never contact GitHub.
    Assert-Rejected 'git push failed'
    Assert-Pending 2
    $pair = Invoke-TestGit rev-parse HEAD
    Invoke-TestGit init -q --bare -b main ../mirror.git
    & ./scripts/Build.ps1 -RetryPush
    Assert-Pending 0
    if ((Invoke-TestGit -C ../mirror.git rev-parse main) -ne $pair) { throw 'Retry lost a checkpoint' }
    & ./scripts/Build.ps1 -Message 'Log only'
    Assert-Pending 1
    & ./scripts/Build.ps1 -Message 'Second pair'
    Assert-Pending 0
    if ((Invoke-TestGit -C ../mirror.git rev-list --count main) -ne 5) { throw 'Unexpected commit count' }
    Write-Host 'Build history regression checks passed.'
} finally {
    Pop-Location
    $item = Get-Item -LiteralPath $root -Force
    if ($item.FullName -ne (Join-Path $temp $name) -or $item.Attributes -band [IO.FileAttributes]::ReparsePoint) {
        throw 'Unexpected fixture path. Skipping cleanup.'
    }
    Remove-Item -LiteralPath $item.FullName -Recurse -Force
}
