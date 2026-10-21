#requires -Version 7.2
[CmdletBinding()]
param([int]$Actor = 0x5986, [string]$Helmet = '00104632')
$ErrorActionPreference = 'Stop'
$repo = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../..'))
$null = . (Join-Path $repo 'tools/Test-Companion.ps1') -Action Status
$lock = [IO.File]::Open((Join-Path $script:HarnessRoot 'state/runner.lock'), 'OpenOrCreate', 'ReadWrite', 'None')
$log = Join-Path $script:Run.logs 'Suit Protocol.log'
$actorHex = '{0:X8}' -f $Actor
$result = @{ outcome='running'; visualReview='pending'; checks=@(); sourceRevision=(git -C $repo rev-parse HEAD); startedAt=[DateTimeOffset]::UtcNow.ToString('o') }
$startLine = @(Get-Content -LiteralPath $log).Count
function Command([string]$Text) { $null = Invoke-ConsoleCommand $Text }
function Since([int]$Line) { return (@(Get-Content -LiteralPath $log | Select-Object -Skip $Line) -join "`n") }
function Dump([string]$Kind) {
    $line = @(Get-Content -LiteralPath $log).Count
    Command ('cgf "SuitProtocolNative.DebugDump' + $Kind + '"')
    $end = if ($Kind -eq 'Companion') { '\[Presentation ' + $actorHex + '\]|no live session' } else { '\[EnvironmentProbe\] ship inSpace=' }
    return Wait-Observed "$Kind dump" { Since $line } { param($s) $s -match $end } 4
}
function Companion([string]$Pattern) { Wait-Observed "companion $Pattern" { Dump 'Companion' } { param($s) $s -match $Pattern } 15 }
function Player([string]$State) { Wait-Observed "player $State" { Dump 'Protocol' } { param($s) $s -match "phase=$State stable=$State desired=$State visual=$State" -and $s -match 'active=false helmetHold=false' } 15 }
function Bind { Command ('cgf "SuitProtocolNative.DebugBindCompanion" ' + $Actor); $null = Companion 'phase=2 desired=1 scene=0 hold=0' }
function Request([bool]$Sealed) { Command ('cgf "SuitProtocolNative.DebugRequestCompanionState" ' + $Actor + ' ' + $Sealed.ToString().ToLowerInvariant()) }
function PlayerRequest([bool]$Sealed) { Command ('cgf "SuitProtocolNative.RequestState" ' + $Sealed.ToString().ToLowerInvariant() + ' 1 50 0') }
function Release { Command ('cgf "SuitProtocolNative.DebugReleaseCompanion" ' + $Actor); $null = Companion 'no live session; saved binding 00000000' }
function Capture([string]$Name) { $null = Save-Capture $Name }
function CaptureMotion([string]$Name) {
    $state = Get-GameState
    if (-not $state.loaded -or $state.snapshotStale) { throw 'Motion capture requires fresh gameplay observations.' }
    # Sixteen full-resolution frames fit the helper's 512 MiB buffer at this
    # fixture's 3442x1441 window size. Actual timestamps, not requested spacing,
    # establish what the capture covered. Review these independently of state.
    $capture = Invoke-Input 'capture' @('--path', (Join-Path $script:Run.path ($Name + '.png')),
        '--frames', '16', '--interval-ms', '150', '--timeout-ms', '20000')
    if (-not $capture.completed -or @($capture.frames).Count -ne 16) { throw 'Incomplete motion capture.' }
    Write-JsonFile (Join-Path $script:Run.path ($Name + '.json')) $capture
    foreach ($frame in $capture.frames) {
        if (-not (Test-Path -LiteralPath $frame.path)) { throw 'Missing motion capture frame.' }
    }
}
function Record([string]$Name, [int]$Line) {
    Since $Line | Set-Content -LiteralPath (Join-Path $script:Run.path ($Name + '.log'))
    $result.checks += $Name
    Write-JsonFile (Join-Path $script:Run.path 'companion-regression.json') $result
    Write-Host "PASS: $Name"
}
try {
    $result.session = Get-GameState
    if (-not $result.session.loaded -or $result.session.snapshotStale -or $result.session.cellFormId -eq 0x2BE3A9) { throw 'Start from the fresh exposed Sarah fixture.' }
    Copy-Item -LiteralPath $PSCommandPath -Destination $script:Run.path
    $line = @(Get-Content -LiteralPath $log).Count
    Bind
    Request $false
    $null = Wait-Observed 'exposed refusal' { Since $line } { param($s) $s -match 'removal rejected by the actor.s native environment conditions' } 4
    $null = Companion 'phase=2 desired=1 scene=0 hold=0'
    Record 'exposed-refusal' $line
    Release
    Command 'coc QASmoke'
    $null = Wait-Observed 'QASmoke loaded' { Get-GameState } { param($s) $s.loaded -and -not $s.snapshotStale -and $s.cellFormId -eq 0x2BE3A9 } 20
    Command ($actorHex + '.moveto player 1.5 2 0')
    Start-Sleep -Seconds 2
    Capture 'indoor-native-outfit'
    Command 'cgf "SuitProtocolNative.SetEnvironmentState" 1'
    $line = @(Get-Content -LiteralPath $log).Count
    Bind
    $sample = Companion 'visual=SEALED showSuit=true suitAllowed=true externalSuitChange=false ownership=0x140'
    Capture 'indoor-bound-helmet'
    Request $false
    $null = Companion 'phase=3 .*scene=[1-9]'
    Start-Sleep -Milliseconds 1000
    CaptureMotion 'sarah-removal-motion'
    $sample = Companion 'phase=0 desired=0 scene=0 hold=0'
    if ($sample -notmatch 'visual=UNSEALED showSuit=true') { throw 'Suit prerequisite was not held during stow.' }
    $null = Player 'SEALED'
    Capture 'sarah-stowed'
    Request $true
    $null = Companion 'phase=1 .*scene=[1-9]'
    Start-Sleep -Milliseconds 1000
    CaptureMotion 'sarah-replacement-motion'
    $null = Companion 'phase=2 desired=1 scene=0 hold=0'
    Capture 'sarah-sealed'
    Record 'sarah-cycle' $line

    $line = @(Get-Content -LiteralPath $log).Count
    PlayerRequest $false
    Request $false
    $null = Companion 'phase=3 .*scene=[1-9]'
    $p = Dump 'Protocol'
    if ($p -notmatch 'phase=UNSEALING' -or $p -notmatch 'active=true') { throw 'Player and Sarah did not overlap.' }
    Capture 'overlapping-removal'
    $null = Companion 'phase=0 desired=0 scene=0 hold=0'
    $null = Player 'UNSEALED'
    Capture 'overlapping-stowed'
    Record 'overlapping-scenes' $line

    $line = @(Get-Content -LiteralPath $log).Count
    Request $true
    PlayerRequest $true
    $null = Companion 'phase=1 .*scene=[1-9]'
    Release
    $p = Dump 'Protocol'
    if ($p -notmatch 'phase=SEALING' -or $p -notmatch 'active=true') { throw 'Player did not continue after companion release.' }
    $null = Player 'SEALED'
    Capture 'released-native-outfit'
    Record 'independent-release' $line

    $line = @(Get-Content -LiteralPath $log).Count
    Bind
    PlayerRequest $false
    Request $false
    $null = Companion 'phase=3 .*scene=[1-9]'
    $p = Dump 'Protocol'
    if ($p -notmatch 'phase=UNSEALING' -or $p -notmatch 'active=true') { throw 'Both actors must be moving before save.' }
    $saveName = 'SPCompanionSuit' + [guid]::NewGuid().ToString('N')
    Command ('save ' + $saveName)
    $null = Wait-Observed 'private motion save and sidecar' { @(Get-ChildItem -LiteralPath $script:SaveRoot -Filter ($saveName + '.*') | Select-Object Name, Extension, Length) } { param($f) @($f | Where-Object Extension -eq '.sfs').Count -eq 1 -and @($f | Where-Object Extension -eq '.osf').Count -eq 1 } 15
    $result.motionSave = @{name=$saveName; files=@(Get-ChildItem -LiteralPath $script:SaveRoot -Filter ($saveName + '.*') | ForEach-Object { @{name=$_.Name; bytes=$_.Length; sha256=(Get-FileHash -LiteralPath $_.FullName).Hash} })}
    $null = Companion 'phase=0 desired=0 scene=0 hold=0'
    Release
    Command 'cgf "SuitProtocolNative.ForceReconciliation"'
    $loadLine = @(Get-Content -LiteralPath $log).Count
    Command ('load ' + $saveName)
    $null = Wait-Observed 'loaded companion ownership' { Since $loadLine } { param($s) $s -match 'restored explicit manual session' -and $s -match 'restored cosmetic ownership 0x1' } 25
    $sample = Companion 'phase=2 desired=1 scene=0 hold=0'
    if ($sample -notmatch 'visual=SEALED showSuit=true suitAllowed=true') { throw 'Loaded suit prerequisite is missing.' }
    $null = Dump 'Protocol'
    Command ($actorHex + '.moveto player 1.5 2 0')
    Start-Sleep -Seconds 2
    Capture 'motion-load-helmet-restored'
    Release
    Capture 'motion-load-release-outfit'
    Record 'motion-save-load-release' $line

    $line = @(Get-Content -LiteralPath $log).Count
    Bind
    Request $false
    $null = Companion 'phase=3 .*scene=[1-9]'
    Command ($actorHex + '.unequipitem ' + $Helmet)
    $null = Companion 'no live session; saved binding 00000000'
    Command ($actorHex + '.equipitem ' + $Helmet)
    Bind
    Release
    Record 'equipment-interruption' $line

    $line = @(Get-Content -LiteralPath $log).Count
    Bind
    Command ($actorHex + '.setav A73F8 0')
    $null = Companion 'no live session; saved binding 00000000'
    Capture 'external-suit-write-respected'
    Bind
    Command ($actorHex + '.setav B120E 1')
    $null = Companion 'no live session; saved binding 00000000'
    Command ($actorHex + '.setav B120E 0')
    Bind
    Start-Sleep -Seconds 2
    Capture 'force-hide-rebound-helmet'
    Release
    Capture 'final-native-outfit'
    Record 'native-and-external-hide-release' $line
    Command 'cgf "SuitProtocolNative.ForceReconciliation"'
    $fixture = Read-JsonFile (Join-Path $script:FixtureRoot 'fixture.json')
    foreach ($file in $fixture.files) {
        $source = Join-Path (Split-Path $fixture.sourceSave -Parent) $file.name
        if ((Get-FileHash -LiteralPath $source).Hash -ne $file.sha256) { throw "Source fixture changed: $source" }
    }
    $result.originalSaveAndSidecarsUnchanged = $true
    $result.outcome = 'passed-state-and-lifecycle'
} catch {
    $result.outcome = 'failed'
    $result.error = $_.ToString()
    throw
} finally {
    $result.finishedAt = [DateTimeOffset]::UtcNow.ToString('o')
    Since $startLine | Set-Content -LiteralPath (Join-Path $script:Run.path 'companion-regression.log')
    Write-JsonFile (Join-Path $script:Run.path 'companion-regression.json') $result
    $lock.Dispose()
}
