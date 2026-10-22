#requires -Version 7.2
param(
    [ValidateSet('Companion','Arrival')][string]$FixtureBackend = 'Companion',
    [switch]$DefinitionsOnly
)
$ErrorActionPreference = 'Stop'
$repo = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../..'))
# Dot-source here, in the caller's script scope, so the fixture's functions and
# ownership configuration survive. Start-SuitCheck acquires the lasting lease.
if (-not $DefinitionsOnly) {
    $null = . (Join-Path $repo "tools/Test-$FixtureBackend.ps1") -Action Status
}

function Start-SuitCheck {
    param(
        [Parameter(Mandatory)][string]$Name,
        [hashtable]$Details = @{},
        [int]$FreshSeconds = 0,
        [switch]$AllowMenus,
        [uint32]$ExpectedCell = 0
    )
    if ((Test-Path variable:script:SuitCheck) -and $script:SuitCheck -and $script:SuitCheck.Lease) { throw 'A Suit check already owns the runner.' }
    $script:log = Join-Path $script:Run.logs 'Suit Protocol.log'
    $script:pap = Join-Path $script:GameDocuments 'Logs/Script/Papyrus.0.log'
    $script:attempt = Get-Date -Format 'HHmmssfff'
    $script:result = @{outcome='running'; visualReview='pending'; checks=@();
        sourceRevision=(git -C $repo rev-parse HEAD); startedAt=[DateTimeOffset]::UtcNow.ToString('o')}
    foreach ($key in $Details.Keys) { $script:result[$key] = $Details[$key] }
    $lease = [IO.File]::Open((Join-Path $script:HarnessRoot 'state/runner.lock'), 'OpenOrCreate', 'ReadWrite', 'None')
    try {
        $script:startLine = @(Get-Content -LiteralPath $script:log).Count
        $script:SuitCheck = @{Name=$Name; Result=$script:result; Lease=$lease; StartLine=$script:startLine;
            Path=(Join-Path $script:Run.path ($script:attempt + '-' + $Name));
            FreshSeconds=$FreshSeconds; AllowMenus=[bool]$AllowMenus; ExpectedCell=$ExpectedCell}
    } catch { $lease.Dispose(); throw }
}

function Command([string[]]$Text, [double]$Wait = 0) {
    foreach ($item in $Text) {
        if ($script:SuitCheck.FreshSeconds) {
            $null = Wait-Observed 'fresh gameplay before command' { Get-GameState } {
                param($state)
                $state.loaded -and -not $state.snapshotStale -and
                    ($script:SuitCheck.AllowMenus -or $state.menus.Count -eq 0) -and
                    (-not $script:SuitCheck.ExpectedCell -or $state.cellFormId -eq $script:SuitCheck.ExpectedCell)
            } $script:SuitCheck.FreshSeconds
        }
        $null = Invoke-ConsoleCommand $item
    }
    if ($Wait -gt 0) { Start-Sleep -Milliseconds ([int]($Wait * 1000)) }
}

# One signature for both logs. -Lines supports per-line assertions without
# creating a second helper or changing the default text-returning contract.
function Since([int]$Line, [string]$File = $script:log, [switch]$Lines) {
    $tail = @(Get-Content -LiteralPath $File | Select-Object -Skip $Line)
    if ($Lines) { return $tail }
    return $tail -join "`n"
}

function Record([string]$Name, [int]$Line = -1) {
    $script:SuitCheck.Result.checks += $Name
    if ($Line -ge 0) {
        Since $Line | Set-Content -LiteralPath (Join-Path $script:Run.path ($Name + '.log'))
        Write-JsonFile ($script:SuitCheck.Path + '.json') $script:SuitCheck.Result
    }
    Write-Host "PASS: $Name"
}

function Set-SuitCheckFailure($Failure) {
    $script:SuitCheck.Result.outcome = 'failed'
    $script:SuitCheck.Result.error = $Failure.ToString()
}

function Complete-SuitCheck([scriptblock]$Cleanup) {
    $check = $script:SuitCheck
    try {
        $cleanupFailure = $null
        try { if ($Cleanup) { . $Cleanup } }
        catch { $cleanupFailure = $_; Set-SuitCheckFailure $_ }
        if ($check.Result.outcome -eq 'running') { $check.Result.outcome = 'passed' }
        $check.Result.finishedAt = [DateTimeOffset]::UtcNow.ToString('o')
        Write-JsonFile ($check.Path + '.json') $check.Result
        Since $check.StartLine | Set-Content -LiteralPath ($check.Path + '.log')
        Add-Evidence $check.Name $check.Result.outcome $check.Result
        if ($cleanupFailure) { throw $cleanupFailure }
    } catch {
        Set-SuitCheckFailure $_
        throw
    } finally {
        $check.Lease.Dispose()
        $check.Lease = $null
    }
}
