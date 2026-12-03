#requires -Version 7.2
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'Harness.ps1')
Start-SuitCheck -Name 'departure' -SourcePath $PSCommandPath -RequireAutomatic
function Dump([string]$kind = 'Protocol') { Get-Dump $Kind }
function Player([string]$pattern) { Wait-Dump $pattern -Timeout 25 -Kind Protocol }
function Sarah([string]$pattern) { Wait-Dump $pattern -Timeout 25 -Kind Companion }
function Cell([uint32]$id) { $null = Wait-Cell $id }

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
    $result[$name + "StartGapSeconds"] = Get-SceneStartGap $evidence $route
}
try {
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
    $line = (Get-LogMark $log)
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

    $removalLine = (Get-LogMark $log)
    WithdrawExit
    BothUnsealed
    CheckStartGap (Since $removalLine) 'head_to_stowed' 'cancelAfterSeal'
    Player '\[DepartureDump\].*active=false'
    Record 'walking-away-restores-indoor-policy'

    # Cancel before Sarah's delay expires. The player's original scene must
    # survive retreat, while Sarah should never start the withdrawn motion.
    $earlyLine = (Get-LogMark $log)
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

    $cancelLine = (Get-LogMark $log)
    ApproachExit
    Player 'active target=SEALED reason=ANTICIPATED_EXPOSURE'
    $bothStarts = Wait-Observed 'both staggered sealing scenes started' { Since $cancelLine } {
        param($s) $s -match 'OSF scene .*stowed_to_head.*actor=00000014' -and
            $s -match 'OSF scene .*stowed_to_head.*actor=00005986'
    } 6
    $starts = [regex]::Matches($bothStarts, 'OSF scene .*stowed_to_head.*handle 0x([0-9a-f]+) actor=(00000014|00005986)')
    $sealHandles = @{}
    foreach ($startLine in $starts) { $sealHandles[$startLine.Groups[2].Value] = [Convert]::ToInt32($startLine.Groups[1].Value, 16) }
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
    BothUnsealed
    ApproachExit
    Start-Sleep -Seconds 2
    Player '\[DepartureDump\].*active=false'
    Player 'state phase=UNSEALED stable=UNSEALED desired=UNSEALED .*mode=MANUAL'
    Sarah 'phase=0 desired=0 scene=0 hold=0 loaded=true .*automatic=true'
    WithdrawExit
    Command 'cgf "OSFSettings.SetEnum" "osf.suit-protocol" "mode" "automatic"'
    BothUnsealed
    Record 'manual-mode-keeps-follower-and-disables-anticipation'

    ApproachExit
    Player '\[DepartureDump\].*active=true'
    BothSealed
    $line = (Get-LogMark $log)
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
} catch { Set-SuitCheckFailure $_; throw } finally {
    Complete-SuitCheck
}
