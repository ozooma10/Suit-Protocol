#requires -Version 7.2
param(
    [ValidatePattern('^[A-Za-z0-9_-]+$')][string]$Label = 'baseline',
    [ValidateRange(1,600)][int]$Seconds = 20,
    [ValidateRange(1,100)][int]$Cycles = 3,
    [switch]$FirstPerson,
    [string]$BenchDirectory,
    [string]$BudgetFile = (Join-Path $PSScriptRoot '../performance-budgets.json')
)
$ErrorActionPreference = 'Stop'
if ($BenchDirectory) {
    $null = . (Join-Path $PSScriptRoot '../../tools/Test-Companion.ps1') -Action Status -BenchDirectory $BenchDirectory
    . (Join-Path $PSScriptRoot 'Harness.ps1') -DefinitionsOnly
} else { . (Join-Path $PSScriptRoot 'Harness.ps1') }
$BudgetFile = (Resolve-Path -LiteralPath $BudgetFile).Path
Start-SuitCheck -Name ('performance-' + $Label) -SourcePath $PSCommandPath -RequireAutomatic -Details @{
    label=$Label; seconds=$Seconds; cycles=$Cycles; firstPerson=[bool]$FirstPerson; windows=@()
}

function Dump-Perf([string]$Name) {
    $text = Read-SuitPerfBoundary
    $text | Set-Content -LiteralPath ($script:SuitCheck.Path + '-' + $Name + '.log')
    return $text
}
function Save-PerformanceCapture([string]$Name) {
    try { $null = Save-Capture $Name }
    catch {
        if ($_.Exception.Message -notlike '*Game window resized during capture*') { throw }
        # Retry only the screenshot, outside the measured window.
        Start-Sleep -Milliseconds 500
        $null = Save-Capture ($Name + '-retry')
    }
}
function Measure-Window([string]$Name, [scriptblock]$Work) {
    $before = Get-GameState
    $process = Get-OwnedGame
    $process.Refresh()
    $threadsBefore = @($process.Threads | ForEach-Object { @{id=$_.Id; cpuMs=$_.TotalProcessorTime.TotalMilliseconds} })
    $ioBefore = Get-CimInstance Win32_Process -Filter ('ProcessId=' + $process.Id) | Select-Object ReadOperationCount,WriteOperationCount,ReadTransferCount,WriteTransferCount
    $null = Dump-Perf ($Name + '-preceding')
    if ($Name -eq 'exterior-idle') {
        # The first boundary retains the one-time initialization and all
        # gameplay ticks since startup, including fixture setup.
        $boot = $script:SuitCheck.Path + '-exterior-idle-preceding.log'
        $result.startupSummary = $script:SuitCheck.Path + '-startup.json'
        $gate = & python (Join-Path $repo 'tools/Summarize-Performance.py') $boot --window transition --require-zone initializeRuntime --budgets $recordedBudgets --output $result.startupSummary
        if ($LASTEXITCODE) {
            # Still collect the gameplay windows. Fail the run after both checks.
            $result.startupFailure = $gate -join [Environment]::NewLine
            Write-Warning $result.startupFailure
        }
        # Keep startup assessment I/O outside the first measured idle window.
        $null = Dump-Perf 'exterior-idle-measurement-start'
    }
    $sceneMark = Get-LogMark
    $process.Refresh()
    $cpu = $process.TotalProcessorTime.TotalMilliseconds
    $clock = [Diagnostics.Stopwatch]::StartNew()
    & $Work
    $elapsed = $clock.Elapsed.TotalMilliseconds
    $process.Refresh()
    $cpu = $process.TotalProcessorTime.TotalMilliseconds - $cpu
    $text = Dump-Perf $Name
    $sceneText = Since $sceneMark
    $threadsAfter = @($process.Threads | ForEach-Object { @{id=$_.Id; cpuMs=$_.TotalProcessorTime.TotalMilliseconds} })
    $ioAfter = Get-CimInstance Win32_Process -Filter ('ProcessId=' + $process.Id) | Select-Object ReadOperationCount,WriteOperationCount,ReadTransferCount,WriteTransferCount
    $after = Get-GameState
    if ($text -notmatch '\[Perf\] frames [1-9]') { throw "No mod ticks in $Name" }
    $scenes = @(foreach ($scene in [regex]::Matches($sceneText, "OSF scene '([^']+)' -> handle (0x[0-9a-fA-F]+) actor=([0-9A-Fa-f]{8})")) {
        @{route=$scene.Groups[1].Value; handle=$scene.Groups[2].Value; actor=$scene.Groups[3].Value}
    })
    $result.windows += @{name=$Name; elapsedMs=$elapsed; processCpuMs=$cpu; before=$before; after=$after; perf=$text;
        threadsBefore=$threadsBefore; threadsAfter=$threadsAfter; ioBefore=$ioBefore; ioAfter=$ioAfter; sceneStarts=$scenes.Count; sceneEvidence=$scenes}
    Write-JsonFile ($script:SuitCheck.Path + '.json') $result
    Record $Name
}
function Both([bool]$Sealed) {
    $arg = $Sealed.ToString().ToLowerInvariant()
    Command ('cgf "SuitProtocolNative.RequestState" ' + $arg + ' 1')
    # Sarah mirrors the player's override through the production follower path.
    $null = Wait-PlayerSettled $(if ($Sealed) {'SEALED'} else {'UNSEALED'})
    $null = Wait-CompanionSettled $(if ($Sealed) {2} else {0})
}
try {
    $recordedBudgets = $script:SuitCheck.Path + '-budgets.json'
    Copy-Item -LiteralPath $BudgetFile -Destination $recordedBudgets
    $result.candidate = Read-JsonFile (Join-Path $script:Run.path 'payload.json')
    Copy-Item -LiteralPath (Join-Path $script:ProfileRoot 'modlist.txt') -Destination ($script:SuitCheck.Path + '-modlist.txt')
    foreach ($ini in 'Starfield.ini','StarfieldCustom.ini','StarfieldPrefs.ini') {
        Copy-Item -LiteralPath (Join-Path $script:ProfileRoot $ini) -Destination ($script:SuitCheck.Path + '-' + $ini)
    }
    Command 'cgf "Game.ForceThirdPerson"'
    Show-FixtureSuits
    $null = Wait-Dump 'breathable=false mode=AUTOMATIC'
    $null = Wait-PlayerSettled SEALED -NoPending
    $roster = Get-Dump Companion
    $alreadyFollowing = $roster -match '\[Companion 00005986\] phase='
    if ($alreadyFollowing) { Command 'cgf "SuitProtocolFollowerTest.WaitSarah"' }
    $null = Wait-Dump 'no live session; saved binding 00000000' -Kind Companion
    Measure-Window 'exterior-idle' { Start-Sleep -Seconds $Seconds }
    if ($alreadyFollowing) { Command 'cgf "SuitProtocolFollowerTest.ResumeSarah"' }
    else { Command 'cgf "SuitProtocolFollowerTest.FollowSarah"' }
    $null = Wait-CompanionSettled 2
    Measure-Window 'exterior-companion' { Start-Sleep -Seconds $Seconds }
    $roster = Get-Dump Companion
    if (-not (Test-CompanionSettled $roster 2) -or $roster -notmatch '\[Companion 00005986\].*automatic=true') {
        throw 'Sarah did not remain bound and sealed through the exterior-companion interval.'
    }
    Measure-Window 'cold-arrival' {
        Command 'coc QASmoke'
        $null = Wait-Cell 0x2BE3A9 -AllowMenus
        Command '00005986.moveto player 1.5 2 0'
        $null = Wait-PlayerSettled UNSEALED
        $null = Wait-CompanionSettled 0
    }
    Save-PerformanceCapture ($attempt + '-stowed-' + $Label)
    Measure-Window 'interior-stowed' { Start-Sleep -Seconds $Seconds }
    for ($cycle = 1; $cycle -le $Cycles; ++$cycle) {
        Measure-Window ('warm-cycle-' + $cycle) { Both $true; Both $false }
    }
    if ($FirstPerson) {
        Command 'cgf "Game.ForceFirstPerson"'
        try { Measure-Window 'first-person-cycle' { Both $true; Both $false } }
        finally { Command 'cgf "Game.ForceThirdPerson"' }
    }
    Save-PerformanceCapture ($attempt + '-cycled-' + $Label)
    # Load the populated vanilla cell directly without depending on a door reference.
    Measure-Window 'cydonia-arrival' {
        Command 'coc CityCydoniaMainLevel'
        $null = Wait-Cell 0x2B3DA2 -AllowMenus
        Command '00005986.moveto player 1.5 2 0'
        $null = Wait-PlayerSettled UNSEALED
        $null = Wait-CompanionSettled 0
    }
    Measure-Window 'cydonia-idle' { Start-Sleep -Seconds $Seconds }
    $null = Get-Dump Both
    Assert-FixtureUnchanged (Read-JsonFile (Join-Path $script:FixtureRoot 'fixture.json'))
    $result.outcome = 'passed-measurement'
    $report = $script:SuitCheck.Path + '.json'
    Write-JsonFile $report $result
    $gate = & python (Join-Path $repo 'tools/Summarize-Performance.py') $report --budgets $recordedBudgets --output ($script:SuitCheck.Path + '-summary.json')
    $gate | Set-Content -LiteralPath ($script:SuitCheck.Path + '-budget-check.txt')
    if ($LASTEXITCODE -ne 0) { throw ($gate -join [Environment]::NewLine) }
    if ($result.ContainsKey('startupFailure')) { throw $result.startupFailure }
} catch { Set-SuitCheckFailure $_; throw } finally { Complete-SuitCheck }
