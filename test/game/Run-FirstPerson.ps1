#requires -Version 7.2
[CmdletBinding()]
param([string]$Label = 'baseline')
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'Harness.ps1') > $null
. (Join-Path $script:HarnessRoot 'scenarios/IntimacyAudioCapture.ps1')
$script:AudioRecording = $null
Start-SuitCheck -Name ('first-person-' + $Label) -SourcePath $PSCommandPath -RequireAutomatic -RequireCell 0x2BE3A9
try {
    foreach ($view in @('First', 'Third')) {
        Command ('cgf "Game.Force' + $view + 'Person"')
        $null = Wait-PlayerSettled UNSEALED
        $recording = Start-AudioRecording ($attempt + '-' + $Label + '-' + $view)
        $line = Get-LogMark
        Command 'cgf "SuitProtocolNative.RequestState" true 1 50 0'
        $null = Wait-Dump 'phase=SEALING.*active=true'
        $null = Wait-PlayerSettled SEALED
        Command 'cgf "SuitProtocolNative.RequestState" false 1 50 0'
        $null = Wait-Dump 'phase=UNSEALING.*active=true'
        $null = Wait-PlayerSettled UNSEALED
        Command @() 4
        Stop-AudioRecording
        if ($Label -eq 'pulse') {
            $tail = Since $line
            $expected = if ($view -eq 'First') { 2 } else { 0 }
            if ([regex]::Matches($tail, '\[HelmetPulse\] start strength=').Count -ne $expected -or
                [regex]::Matches($tail, '\[HelmetPulse\] stopped').Count -ne $expected) {
                throw "$view expected $expected completed pulses."
            }
        }
        Record ($view + '-animated-cycle') $line
        $null = Save-Capture ($attempt + '-' + $Label + '-' + $view)
    }
    Command 'cgf "Game.ForceFirstPerson"'
    Command @('player.setav 000B120B 0', 'cgf "SuitProtocolNative.ForceReconciliation"')
    $null = Wait-PlayerSettled SEALED
    Command 'player.cf "Actor.DrawWeapon"'
    $null = Wait-Dump 'blocker=WEAPON_DRAWN'
    $line = Get-LogMark
    $null = Start-AudioRecording ($attempt + '-' + $Label + '-fallback')
    Command 'player.setav 000B120B 1'
    $null = Wait-PlayerSettled UNSEALED -Timeout 20
    # Retain the whole release composite, including mixer/dispatch latency.
    Command @() 4
    Stop-AudioRecording
    $tail = Since $line
    if ($tail -notmatch 'used the vanilla instant swap') { throw 'Missing Automatic fallback.' }
    if ($tail -match 'OSF scene.*actor=00000014') { throw 'Fallback unexpectedly started a player scene.' }
    if ($Label -eq 'pulse' -and
        ([regex]::Matches($tail, '\[HelmetPulse\] start strength=').Count -ne 1 -or
         [regex]::Matches($tail, '\[HelmetPulse\] stopped').Count -ne 1)) {
        throw 'Fallback expected one completed pulse.'
    }
    Record 'automatic-fallback-without-scene' $line
    Command 'player.cf "Actor.SheatheWeapon"'
} catch { Set-SuitCheckFailure $_; throw }
finally {
    if ($script:AudioRecording) { Stop-AudioRecording }
    Complete-SuitCheck
}
