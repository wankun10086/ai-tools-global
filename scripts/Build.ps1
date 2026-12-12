#requires -Version 7.0
# Maintainer builds only. Review and stage the intended inputs before running.
[CmdletBinding(DefaultParameterSetName='Status')]
param(
    [Parameter(Mandatory, ParameterSetName='Build')]
    [ValidatePattern('^[^\r\n]*\S[^\r\n]*$')]
    [string] $Message,
    [Parameter(ParameterSetName='Status')] [switch] $Status,
    [Parameter(Mandatory, ParameterSetName='Retry')] [switch] $RetryPush
)
$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $false

function Invoke-RepoGit {
    $result = & git @args
    if ($LASTEXITCODE -ne 0) { $result | Write-Host; throw "git $($args[0]) failed ($LASTEXITCODE)" }
    $result
}

function Assert-ReviewedInputs {
    if ((Invoke-RepoGit diff --name-only) -or (Invoke-RepoGit ls-files --others --exclude-standard)) {
        throw 'Review and stage only the intended changes. Isolate unrelated work before a recorded build.'
    }
    $paths = Invoke-RepoGit diff --cached --name-only --diff-filter=ACMRT
    if ($paths -match '(^|/)(\.env($|\.)|\.local/|dist/|build/|artifacts/|node_modules/)|\.(key|pem|pfx|p12|exe|msix|zip|log)$') {
        throw 'Remove secrets, local files and build products from the index.'
    }
    Invoke-RepoGit diff --cached --check
}

function Invoke-BuildStep([string]$Name, [string]$Program, [string[]]$Arguments) {
    $failure = 'could not run'
    try {
        & $Program @Arguments
        if ($LASTEXITCODE -eq 0) { return }
        $failure = "exit $LASTEXITCODE"
        throw "$Name failed ($failure)"
    } catch {
        # Never publish raw console output, provider payloads or machine paths.
        $time = [DateTimeOffset]::Now.ToString('yyyy-MM-ddTHH:mm:ss.fffzzz')
        Add-Content -LiteralPath BUG_LOG.md -Encoding utf8 -Value @"

### $time | OPEN | $Name ($failure)

- Reproduce with the recorded build command on base $base, staged tree $tree.
- Cause, fix and regression check pending review. Link repeat occurrences here.
"@
        throw
    }
}

function Sync-BuildPair {
    $headId = Invoke-RepoGit rev-parse HEAD
    $body = Invoke-RepoGit log -1 --format=%B
    if ($body -cnotcontains "$marker 2/2") { throw 'Only a completed pair at HEAD can be pushed.' }
    Invoke-RepoGit push origin "HEAD:refs/heads/$branch"
    $remote = Invoke-RepoGit ls-remote --exit-code --refs origin "refs/heads/$branch"
    if (($remote -split '\s+')[0] -ne $headId) { throw 'Remote hash mismatch. Keep the local commits and retry.' }
    Write-Host "Verified origin/$branch at $headId (0/2 pending)"
}

Push-Location (Split-Path -Parent $PSScriptRoot)
$lock = $null
try {
    $gitDir = Invoke-RepoGit rev-parse --absolute-git-dir
    $lock = [IO.File]::Open((Join-Path $gitDir 'record-build.lock'), 'OpenOrCreate', 'ReadWrite', 'None')
    $branch = Invoke-RepoGit symbolic-ref --short HEAD
    $base = Invoke-RepoGit rev-parse HEAD
    $marker = "Build-Checkpoint: $branch"
    $tracking = "refs/remotes/origin/$branch"
    $range = if (Invoke-RepoGit for-each-ref --format='%(refname)' $tracking | Where-Object { $_ -ceq $tracking }) {
        "$tracking..HEAD"
    } else { 'HEAD' }
    # Git commits are the durable counter, scoped to this branch and excluding merges from other branches.
    $pending = @(Invoke-RepoGit log --first-parent --format=%H --fixed-strings "--grep=$marker " $range '--' BUILD_LOG.md)
    Write-Host "$branch $($pending.Count)/2 pending"
    if ($PSCmdlet.ParameterSetName -eq 'Status') { return }

    $plan = Import-PowerShellDataFile -LiteralPath (Join-Path $PSScriptRoot 'BuildPlan.psd1')
    $expected = $plan.Origin
    if (!$expected -or !$plan.Steps.Count) { throw 'Incomplete build plan.' }
    if ((Invoke-RepoGit remote get-url origin) -ne $expected -or
        ((Invoke-RepoGit remote get-url --push --all origin) -join '') -ne $expected) {
        throw 'Unexpected origin. Verify the repository before recording a build.'
    }
    if ($RetryPush) { Sync-BuildPair; return }
    if ($pending.Count -ge 2) { throw 'A pair is waiting. Run with -RetryPush before starting another pair.' }
    Assert-ReviewedInputs
    $tree = Invoke-RepoGit write-tree
    $slot = $pending.Count + 1
    foreach ($step in $plan.Steps) {
        if ($step.Unless -and (Test-Path -LiteralPath $step.Unless)) { continue }
        Invoke-BuildStep $step.Name $step.Program $step.Arguments
    }

    Assert-ReviewedInputs
    if ((Invoke-RepoGit write-tree) -ne $tree -or (Invoke-RepoGit rev-parse HEAD) -ne $base -or
        (Invoke-RepoGit symbolic-ref --short HEAD) -cne $branch) {
        throw 'Inputs changed during the build. Review them before recording a checkpoint.'
    }
    $time = [DateTimeOffset]::Now.ToString('yyyy-MM-ddTHH:mm:sszzz')
    Add-Content -LiteralPath BUILD_LOG.md -Encoding utf8 -Value "- $time | $branch | $slot/2 | $Message"
    Invoke-RepoGit add '--' BUILD_LOG.md
    Invoke-RepoGit commit -m $Message -m "$marker $slot/2"
    if ($slot -eq 2) { Sync-BuildPair }
    else { Write-Host '1/2 recorded locally. The next successful build pushes both commits.' }
} finally {
    if ($lock) { $lock.Dispose() }
    Pop-Location
}
