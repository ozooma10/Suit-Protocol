#requires -Version 7.2
$ErrorActionPreference = 'Stop'
$repo = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../..'))
$null = . (Join-Path $repo 'tools/Test-Companion.ps1') -Action Status
if (-not $script:Run.automaticCompanion) { throw 'Start a fresh fixture with -Automatic first.' }
$lock = [IO.File]::Open((Join-Path $script:HarnessRoot 'state/runner.lock'), 'OpenOrCreate', 'ReadWrite', 'None')
$log = Join-Path $script:Run.logs 'Suit Protocol.log'
$startLine = @(Get-Content -LiteralPath $log).Count
$attempt = Get-Date -Format 'HHmmss'
$result = @{outcome='running'; visualReview='pending'; checks=@(); sourceRevision=(git -C $repo rev-parse HEAD)}
function Command([string]$text) { $null = Invoke-ConsoleCommand $text }
function Since([int]$line) { @(Get-Content -LiteralPath $log | Select-Object -Skip $line) -join "`n" }
function Dump([string]$kind = 'Protocol') {
    $line = @(Get-Content -LiteralPath $log).Count
    Command ('cgf "SuitProtocolNative.DebugDump' + $kind + '"')
    $end = if ($kind -eq 'Companion') { '\[Presentation 00005986\]|no live session' } else { '\[EnvironmentProbe\] ship inSpace=' }
    Wait-Observed ($kind + ' dump') { Since $line } { param($s) $s -match $end } 4
}
function Player([string]$pattern) { $null = Wait-Observed $pattern { Dump } { param($s) $s -match $pattern } 25 }
function Sarah([string]$pattern) { $null = Wait-Observed $pattern { Dump 'Companion' } { param($s) $s -match $pattern } 25 }
function Cell([uint32]$id) {
    $null = Wait-Observed ('cell {0:X8}' -f $id) { Get-GameState } {
        param($s) $s.loaded -and -not $s.snapshotStale -and $s.cellFormId -eq $id -and $s.menus.Count -eq 0
    } 35
}
function Record([string]$name) { $result.checks += $name; Write-Host "PASS: $name" }
function Capture([string]$name) { $null = Save-Capture ($attempt + '-' + $name) }
function WithdrawExit {
    Command 'cgf "SuitProtocolDepartureTest.Position" 5.0'
    Start-Sleep -Milliseconds 1200
}
function ApproachExit {
    WithdrawExit
    Command 'cgf "SuitProtocolDepartureTest.Approach"'
}
function BothUnsealed {
    Player 'state phase=UNSEALED stable=UNSEALED desired=UNSEALED .*active=false'
    Sarah 'phase=0 desired=0 scene=0 hold=0 loaded=true .*automatic=true'
}
function BothSealed {
    Player 'state phase=SEALED stable=SEALED desired=SEALED .*active=false'
    Sarah 'phase=2 desired=1 scene=0 hold=0 loaded=true .*automatic=true'
}
function CheckStartGap([string]$evidence, [string]$route, [string]$name) {
    $starts = [regex]::Matches($evidence, ('(?m)^\[(\d\d:\d\d:\d\d\.\d\d\d)\].*OSF scene .*' + $route + '.* -> handle 0x(?!00000000)[0-9a-f]+ actor=(00000014|00005986)'))
    $playerStart = @($starts | Where-Object { $_.Groups[2].Value -eq '00000014' })[0]
    $companionStart = @($starts | Where-Object { $_.Groups[2].Value -eq '00005986' })[0]
    if (-not $playerStart -or -not $companionStart) { throw "Both $name scene starts were not observed." }
    $gap = ([TimeSpan]::Parse($companionStart.Groups[1].Value) - [TimeSpan]::Parse($playerStart.Groups[1].Value)).TotalSeconds
    if ($gap -lt 0) { $gap += 86400 }
    if ($gap -lt 1.99 -or $gap -gt 3.5) { throw "Unexpected $name start gap: $gap seconds." }
    $result[$name + 'StartGapSeconds'] = $gap
}
try {
    Copy-Item -LiteralPath $PSCommandPath -Destination $script:Run.path
    $result.session = Get-GameState
    $settingsLog = Join-Path $script:Run.logs 'OSF Settings.log'
    if (-not ((Get-Content -LiteralPath $settingsLog -Raw) -match [regex]::Escape($script:Run.settingsValues))) { throw 'Private Settings isolation not confirmed.' }
    Command 'cgf "SuitProtocolFollowerTest.FollowSarah"'
    Command 'coc CityCydoniaMainLevel'
    Cell 0x2B3DA2
    # Short move first; console SetPos updates one coordinate at a time.
    Command 'player.moveto 002B3BC7'
    Command 'player.setpos x -36.5915'
    Command 'player.setpos y -20.5033'
    Command 'player.setpos z -20.9441'
    Command 'player.setangle x 0'
    Command 'player.setangle z 180'
    Command 'cgf "Game.ForceFirstPerson"'
    Command '00005986.moveto player 3 3 0'
    BothUnsealed

    Command '002B3BC7.lock 100'
    ApproachExit
    Start-Sleep -Seconds 2
    Player '\[DepartureDump\].*active=false'
    BothUnsealed
    $line = @(Get-Content -LiteralPath $log).Count
    Command '002B3BC7.unlock'
    Record 'locked-exit-does-not-seal'

    WithdrawExit
    Start-Sleep -Seconds 2
    Player '\[DepartureDump\] nearby=002B3BC7 .*armed=false active=false'
    BothUnsealed
    Record 'standing-near-exit-does-not-seal'
    ApproachExit
    Player '\[DepartureDump\] nearby=002B3BC7 .*active=true'
    BothSealed
    $evidence = Since $line
    foreach ($actor in @('00000014','00005986')) {
        if ($evidence -notmatch ("OSF scene .*stowed_to_head.*actor=$actor")) { throw "No animated pre-departure seal for $actor." }
    }
    CheckStartGap $evidence 'stowed_to_head' 'departure'
    Cell 0x2B3DA2
    Capture 'departure-both-sealed-before-activation'
    Record 'approach-without-targeting-seals-both-actors-before-activation'

    Command 'player.setangle z 90'
    Start-Sleep -Seconds 2
    Player '\[DepartureDump\] nearby=002B3BC7 .*active=true'
    BothSealed
    Record 'camera-turn-does-not-cancel-departure'

    $removalLine = @(Get-Content -LiteralPath $log).Count
    WithdrawExit
    BothUnsealed
    CheckStartGap (Since $removalLine) 'head_to_stowed' 'cancelAfterSeal'
    Player '\[DepartureDump\].*active=false'
    Record 'walking-away-restores-indoor-policy'

    # Cancel before Sarah's delay expires. The player's original scene must
    # survive retreat, while Sarah should never start the withdrawn motion.
    $earlyLine = @(Get-Content -LiteralPath $log).Count
    ApproachExit
    Player 'active target=SEALED reason=ANTICIPATED_EXPOSURE'
    $playerStart = [regex]::Match((Since $earlyLine), 'OSF scene .*stowed_to_head.*handle 0x([0-9a-f]+) actor=00000014')
    if (-not $playerStart.Success) { throw 'Player sealing scene was not observed before early cancellation.' }
    $playerHandle = [Convert]::ToInt32($playerStart.Groups[1].Value, 16)
    WithdrawExit
    $null = Wait-Observed 'both actors withdrew early departure intent' { Since $earlyLine } {
        param($s) $s -match '\[Departure\] player anticipation released' -and
            $s -match '\[Departure\] companion 00005986 anticipation released'
    } 4
    if ((Dump) -notmatch ('active handle=' + $playerHandle + ' committed=')) {
        throw 'Player sealing scene did not survive early retreat (or the observation window was missed).'
    }
    BothUnsealed
    $earlyEvidence = Since $earlyLine
    if ($earlyEvidence -match 'OSF scene .*stowed_to_head.*actor=00005986') {
        throw 'Sarah started sealing before early cancellation was observed; the queued-cancellation window was missed.'
    }
    if ($earlyEvidence -notmatch 'OSF scene .*head_to_stowed.*actor=00000014' -or
        [regex]::Matches($earlyEvidence, 'OSF scene .*stowed_to_head.*actor=00000014').Count -ne 1) {
        throw 'Early cancellation must finish one player seal and animate ordinary removal.'
    }
    Record 'early-cancel-preserves-player-motion-and-withdraws-queued-companion'

    $cancelLine = @(Get-Content -LiteralPath $log).Count
    ApproachExit
    Player 'active target=SEALED reason=ANTICIPATED_EXPOSURE'
    $bothStarts = Wait-Observed 'both staggered sealing scenes started' { Since $cancelLine } {
        param($s) $s -match 'OSF scene .*stowed_to_head.*actor=00000014' -and
            $s -match 'OSF scene .*stowed_to_head.*actor=00005986'
    } 6
    $starts = [regex]::Matches($bothStarts, 'OSF scene .*stowed_to_head.*handle 0x([0-9a-f]+) actor=(00000014|00005986)')
    $sealHandles = @{}
    foreach ($start in $starts) { $sealHandles[$start.Groups[2].Value] = [Convert]::ToInt32($start.Groups[1].Value, 16) }
    if ($sealHandles.Count -ne 2) { throw 'Both sealing scene handles must be observed before cancellation.' }
    WithdrawExit
    $null = Wait-Observed 'both actors withdrew departure intent' { Since $cancelLine } {
        param($s) $s -match '\[Departure\] player anticipation released' -and
            $s -match '\[Departure\] companion 00005986 anticipation released'
    } 4
    # The player may finish naturally during this later observation. The early
    # case covers its active handle; Sarah's original scene must still survive.
    $sarahDuringCancel = Dump 'Companion'
    if ($sarahDuringCancel -notmatch ('phase=1 desired=1 scene=' + $sealHandles['00005986'] + ' hold=0')) {
        throw 'Sarah sealing scene did not survive retreat (or the observation window was missed).'
    }
    BothUnsealed
    $cancelEvidence = Since $cancelLine
    foreach ($actor in @('00000014','00005986')) {
        if ($cancelEvidence -notmatch ("OSF scene .*head_to_stowed.*actor=$actor")) {
            throw "Cancellation did not animate ordinary removal for $actor."
        }
        if ([regex]::Matches($cancelEvidence, "OSF scene .*stowed_to_head.*actor=$actor").Count -ne 1) {
            throw "Cancellation restarted sealing for $actor."
        }
    }
    Record 'cancel-during-sealing-preserves-motion-then-animates-removal'

    Command 'cgf "OSFSettings.SetEnum" "osf.suit-protocol" "mode" "manual"'
    Player 'mode=MANUAL'
    Sarah 'no live session; saved binding 00000000'
    ApproachExit
    Start-Sleep -Seconds 2
    Player '\[DepartureDump\].*active=false'
    Player 'state phase=UNSEALED stable=UNSEALED desired=UNSEALED .*mode=MANUAL'
    WithdrawExit
    Command 'cgf "OSFSettings.SetEnum" "osf.suit-protocol" "mode" "follow_game"'
    BothUnsealed
    Record 'manual-mode-releases-and-disables-anticipation'

    ApproachExit
    Player '\[DepartureDump\].*active=true'
    BothSealed
    $line = @(Get-Content -LiteralPath $log).Count
    Command '002B3BC7.activate player'
    Cell 0x2C7792
    BothSealed
    Player '\[DepartureDump\].*active=false'
    if ((Since $line) -match 'OSF scene .*head_to_stowed') { throw 'An actor began removing its helmet during exposed departure.' }
    Capture 'departure-exterior-sealed'
    Record 'real-exit-keeps-both-sealed-and-clears-intent'

    Command '002DC7E0.activate player'
    Cell 0x2B3DA2
    WithdrawExit
    BothUnsealed
    Capture 'departure-return-indoors'
    Record 'return-indoors-resumes-ordinary-arrival'
    $result.outcome = 'passed'
} catch {
    $result.outcome = 'failed'; $result.error = $_.Exception.Message
    throw
} finally {
    $result.finishedAt = (Get-Date).ToUniversalTime().ToString('o')
    Write-JsonFile (Join-Path $script:Run.path ($attempt + '-departure.json')) $result
    Since $startLine | Set-Content (Join-Path $script:Run.path ($attempt + '-departure.log'))
    $lock.Dispose()
}
