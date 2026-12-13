#requires -Version 7.0
# Exercise the real script against a disposable checkout and a local bare remote.
$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $false

function Invoke-TestGit {
    $lines = & git @args
    if ($LASTEXITCODE -ne 0) { throw "Fixture git $($args[0]) failed" }
    $lines
}

function Assert-Pending([int] $Count, [string] $Detail = '') {
    $status = @(& ./scripts/Build.ps1 -Status 6>&1)
    if ("$($status[0])" -notlike "* $Count/2 pending" -or "$status" -notlike "*$Detail*") {
        throw "Unexpected status: $status"
    }
}

function Assert-Rejected([string] $Pattern, [scriptblock] $Action = { & ./scripts/Build.ps1 -Message 'Fixture build' }) {
    try { & $Action 2>$null }
    catch {
        if ($_.Exception.Message -notmatch $Pattern) { throw }
        return
    }
    throw "Expected rejection: $Pattern"
}

function Assert-Deployments([string[]] $Expected = @()) {
    $actual = @(Get-Content -LiteralPath .git/fixture-deployments -ErrorAction SilentlyContinue)
    if (($actual -join ',') -cne ($Expected -join ',')) { throw "Unexpected deployments: $actual" }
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
    Deploy = @{ Branch = 'main'; Program = 'pwsh'; Arguments = @('-NoProfile','-File','scripts/Fixture-Deploy.ps1') }
    Steps = @(
        @{ Name = 'Fixture'; Program = 'git'; Arguments = @('diff','--cached','--quiet','--','broken') }
    )
}
'@ | Set-Content -LiteralPath scripts/BuildPlan.psd1
    @'
param([Parameter(Mandatory)][string]$Commit)
$ErrorActionPreference = 'Stop'
Add-Content -LiteralPath .git/fixture-deployments -Value $Commit
if ($Commit -cne (git rev-parse HEAD) -or $Commit -cne (git -C ../mirror.git rev-parse main)) { exit 12 }
if (Test-Path -LiteralPath .git/fail-deployment) { exit 13 }
'@ | Set-Content -LiteralPath scripts/Fixture-Deploy.ps1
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
    Assert-Pending 2 '-RetryPush'
    Assert-Deployments
    $pair = Invoke-TestGit rev-parse HEAD
    Invoke-TestGit init -q --bare -b main ../mirror.git
    # Simulate a successful push followed by a failed ls-remote verification.
    Invoke-TestGit -C ../mirror.git config uploadpack.hideRefs refs/heads/main
    Assert-Rejected 'git ls-remote failed' { & ./scripts/Build.ps1 -RetryPush }
    if ((Invoke-TestGit rev-parse origin/main) -ne $pair) { throw 'Fixture push did not update the tracking ref' }
    Assert-Pending 2 '-RetryPush'
    Assert-Deployments
    Assert-Rejected 'A pair is waiting'
    Invoke-TestGit -C ../mirror.git config --unset uploadpack.hideRefs
    & ./scripts/Build.ps1 -RetryPush
    Assert-Pending 0
    if ((Invoke-TestGit -C ../mirror.git rev-parse main) -ne $pair) { throw 'Retry lost a checkpoint' }
    & ./scripts/Build.ps1 -RetryPush
    Assert-Rejected 'No VPS deployment pending' { & ./scripts/Build.ps1 -RetryDeploy }
    Assert-Deployments @($pair)

    Invoke-TestGit switch -q feature/test
    & ./scripts/Build.ps1 -Message 'Feature first'
    Assert-Pending 1
    & ./scripts/Build.ps1 -Message 'Feature second'
    Assert-Pending 0
    if ((Invoke-TestGit -C ../mirror.git rev-parse feature/test) -ne (Invoke-TestGit rev-parse HEAD)) {
        throw 'Feature branch was not pushed'
    }
    Assert-Rejected 'No VPS deployment pending' { & ./scripts/Build.ps1 -RetryDeploy }
    Assert-Deployments @($pair)
    Invoke-TestGit switch -q main
    & ./scripts/Build.ps1 -Message 'Log only'
    Assert-Pending 1
    Assert-Deployments @($pair)
    Set-Content -LiteralPath .git/fail-deployment -Value 'fail'
    Assert-Rejected 'VPS deployment failed.*-RetryDeploy.*exit 13'
    $second = Invoke-TestGit rev-parse HEAD
    Assert-Pending 0 '-RetryDeploy'
    Assert-Deployments @($pair,$second)
    & ./scripts/Build.ps1 -RetryPush
    Assert-Deployments @($pair,$second)

    # A stale retry must neither rewind the mirror nor publish another commit.
    Invoke-TestGit -C ../mirror.git update-ref refs/heads/main $pair $second
    Assert-Rejected 'Remote hash mismatch' { & ./scripts/Build.ps1 -RetryDeploy }
    Assert-Deployments @($pair,$second)
    Invoke-TestGit -C ../mirror.git update-ref refs/heads/main $second $pair
    Remove-Item -LiteralPath .git/fail-deployment
    & ./scripts/Build.ps1 -RetryDeploy
    Assert-Pending 0
    Assert-Deployments @($pair,$second,$second)
    Assert-Rejected 'No VPS deployment pending' { & ./scripts/Build.ps1 -RetryDeploy }
    if ((Invoke-TestGit -C ../mirror.git rev-list --count main) -ne 5) { throw 'Unexpected commit count' }

    # A failed deployment must not block a fix, or allow a stale retry to win.
    & ./scripts/Build.ps1 -Message 'Third pair starts'
    Set-Content -LiteralPath .git/fail-deployment -Value 'fail'
    Assert-Rejected 'VPS deployment failed'
    $third = Invoke-TestGit rev-parse HEAD
    Assert-Pending 0 '-RetryDeploy'
    Remove-Item -LiteralPath .git/fail-deployment
    & ./scripts/Build.ps1 -Message 'Fix starts'
    Assert-Pending 1 'HEAD changed'
    Assert-Rejected 'HEAD changed' { & ./scripts/Build.ps1 -RetryDeploy }
    Assert-Deployments @($pair,$second,$second,$third)
    & ./scripts/Build.ps1 -Message 'Fix verified'
    Assert-Pending 0
    $fixed = Invoke-TestGit rev-parse HEAD
    Assert-Deployments @($pair,$second,$second,$third,$fixed)
    Write-Host 'Build history, sync and deployment regression checks passed.'
} finally {
    Pop-Location
    $item = Get-Item -LiteralPath $root -Force
    if ($item.FullName -ne (Join-Path $temp $name) -or $item.Attributes -band [IO.FileAttributes]::ReparsePoint) {
        throw 'Unexpected fixture path. Skipping cleanup.'
    }
    Remove-Item -LiteralPath $item.FullName -Recurse -Force
}
