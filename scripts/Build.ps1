#requires -Version 7.0
# Maintainer builds only. Review and stage the intended inputs before running.
[CmdletBinding(DefaultParameterSetName='Status')]
param(
    [Parameter(Mandatory, ParameterSetName='Build')]
    [ValidatePattern('^[^\r\n]*\S[^\r\n]*$')]
    [string] $Message,
    [Parameter(ParameterSetName='Status')] [switch] $Status,
    [Parameter(Mandatory, ParameterSetName='Retry')] [switch] $RetryPush,
    [Parameter(Mandatory, ParameterSetName='Deploy')] [switch] $RetryDeploy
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

# A push may update origin/main locally before ls-remote succeeds. Persist the
# next action across invocations, independently of the Git-based build count.
function Save-SyncState([string]$Commit, [string]$Phase) {
    $states[$branch] = @{ Commit = $Commit; Phase = $Phase }
    [IO.File]::WriteAllText("$statePath.tmp", ($states | ConvertTo-Json -Depth 4))
    [IO.File]::Move("$statePath.tmp", $statePath, $true)
}

function Assert-PairHead([string]$Commit) {
    if ((Invoke-RepoGit rev-parse HEAD) -cne $Commit -or
        (Invoke-RepoGit symbolic-ref --short HEAD) -cne $branch) {
        throw "HEAD or branch changed. Expected $branch at $Commit."
    }
    $body = Invoke-RepoGit log -1 --format=%B $Commit
    if ($body -cnotcontains "$marker 2/2") { throw 'Only a completed pair at HEAD can be synchronized.' }
}

function Assert-RemoteCommit([string]$Commit) {
    $remote = Invoke-RepoGit ls-remote --exit-code --refs origin "refs/heads/$branch"
    if (($remote -split '\s+')[0] -cne $Commit) { throw "Remote hash mismatch. Expected origin/$branch at $Commit." }
}

function Publish-VerifiedPair([string]$Commit) {
    if (!$deployBranch) { throw 'VPS deployment is not enabled on this branch.' }
    Assert-PairHead $Commit
    $program = $plan.Deploy.Program
    $parameters = @($plan.Deploy.Arguments) + $Commit
    try {
        & $program @parameters
        if ($LASTEXITCODE -ne 0) { throw "exit $LASTEXITCODE" }
    } catch {
        throw "VPS deployment failed for $Commit. GitHub is synchronized. Run -RetryDeploy after resolving the failure. $_"
    }
    Save-SyncState $Commit 'complete'
    Write-Host "Verified VPS deployment for $Commit"
}

function Sync-BuildPair([string]$Commit) {
    Assert-PairHead $Commit
    Save-SyncState $Commit 'push'
    try {
        Invoke-RepoGit push origin "${Commit}:refs/heads/$branch"
        Assert-RemoteCommit $Commit
    } catch {
        throw "Synchronization incomplete. Keep the local commits and run -RetryPush. $_"
    }
    Write-Host "Verified origin/$branch at $Commit (0/2 pending)"
    if ($deployBranch) {
        Save-SyncState $Commit 'deploy'
        Publish-VerifiedPair $Commit
    } else {
        Save-SyncState $Commit 'complete'
    }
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
    $statePath = Join-Path $gitDir 'record-build-sync.json'
    $states = @{}
    if (Test-Path -LiteralPath $statePath) {
        $states = Get-Content -LiteralPath $statePath -Raw | ConvertFrom-Json -AsHashtable
    }
    $sync = $states[$branch]
    $count = if ($sync.Phase -eq 'push') { 2 } else { $pending.Count }
    Write-Host "$branch $count/2 pending"
    if ($sync.Phase -eq 'push') { Write-Host "Push or hash verification pending: $($sync.Commit) (-RetryPush)" }
    if ($sync.Phase -eq 'deploy') {
        if ($sync.Commit -ceq $base) { Write-Host "VPS deployment pending: $base (-RetryDeploy)" }
        else { Write-Host "VPS deployment pending: $($sync.Commit). HEAD changed. The next verified pair will supersede it." }
    }
    if ($PSCmdlet.ParameterSetName -eq 'Status') { return }

    $plan = Import-PowerShellDataFile -LiteralPath (Join-Path $PSScriptRoot 'BuildPlan.psd1')
    $expected = $plan.Origin
    if (!$expected -or !$plan.Steps.Count) { throw 'Incomplete build plan.' }
    if ((Invoke-RepoGit remote get-url origin) -ne $expected -or
        ((Invoke-RepoGit remote get-url --push --all origin) -join '') -ne $expected) {
        throw 'Unexpected origin. Verify the repository before recording a build.'
    }
    $deployBranch = $branch -ceq 'main' -and $branch -ceq $plan.Deploy.Branch
    if ($RetryDeploy) {
        if (!$deployBranch -or $sync.Phase -ne 'deploy') { throw 'No VPS deployment pending for this branch.' }
        if ($sync.Commit -cne $base) { throw 'HEAD changed. Wait for the next verified pair to deploy.' }
        Assert-RemoteCommit $base
        Publish-VerifiedPair $base
        return
    }
    if ($RetryPush) {
        if ($sync.Phase -eq 'push') { Sync-BuildPair $sync.Commit }
        elseif ($sync.Commit -ceq $base) { Write-Host 'Pair already synchronized. No push or deployment performed.' }
        elseif ($pending.Count -eq 2) { Sync-BuildPair $base }
        else { throw 'No push pending for this branch.' }
        return
    }
    if ($count -ge 2) { throw 'A pair is waiting. Run with -RetryPush before starting another pair.' }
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
    if ($slot -eq 2) { Sync-BuildPair (Invoke-RepoGit rev-parse HEAD) }
    else { Write-Host '1/2 recorded locally. The next successful build pushes both commits.' }
} finally {
    if ($lock) { $lock.Dispose() }
    Pop-Location
}
