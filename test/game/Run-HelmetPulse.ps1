#requires -Version 7.2
[CmdletBinding()]
param()
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'Harness.ps1') > $null
. (Join-Path $script:HarnessRoot 'scenarios/IntimacyAudioCapture.ps1')
$script:AudioRecording = $null
Start-SuitCheck -Name 'helmet-pulse' -SourcePath $PSCommandPath -RequireAutomatic -RequireCell 0x2BE3A9
function Assert-Pulses([int]$Line, [int]$Count, [string]$Label) {
    $tail = Since $Line
    $starts = [regex]::Matches($tail, '\[HelmetPulse\] start strength=').Count
    $stops = [regex]::Matches($tail, '\[HelmetPulse\] stopped').Count
    if ($starts -ne $Count -or $stops -ne $Count) { throw "$Label expected $Count completed pulses, found $starts starts and $stops stops" }
    Record $Label $Line
}
try {
    Command 'cgf "Game.ForceFirstPerson"'
    $null = Wait-PlayerSettled UNSEALED
    foreach ($external in @($false, $true)) {
        if ($external) { Command 'imod 001EB726 0.4' 1 }
        $label = if ($external) { 'same-form-isolation' } else { 'instant' }
        $null = Start-AudioRecording ($attempt + '-pulse-' + $label)
        $line = Get-LogMark
        Command @() 1
        Command 'cgf "SuitProtocolNative.RequestState" true 1 50 1' 1
        $null = Wait-PlayerSettled SEALED
        Command 'cgf "SuitProtocolNative.RequestState" false 1 50 1' 1
        $null = Wait-PlayerSettled UNSEALED
        Command @() 1
        Stop-AudioRecording
        Assert-Pulses $line 2 $label
        if ($external) { Command 'rimod 001EB726' 1 }
    }
    $line = Get-LogMark
    Command 'cgf "SuitProtocolNative.ForceReconciliation"' 1
    Command 'cgf "Game.ForceThirdPerson"'
    Command 'cgf "SuitProtocolNative.RequestState" true 1 50 1' 1
    $null = Wait-PlayerSettled SEALED
    Command 'cgf "SuitProtocolNative.RequestState" false 1 50 1' 1
    $null = Wait-PlayerSettled UNSEALED
    Command 'cgf "Game.ForceFirstPerson"' 2
    Assert-Pulses $line 0 'reconcile-third-person-and-return-are-silent'
    $line = Get-LogMark
    Command @() 12
    Assert-Pulses $line 0 'no-periodic-pulses'
} catch { Set-SuitCheckFailure $_; throw }
finally {
    if ($script:AudioRecording) { Stop-AudioRecording }
    Complete-SuitCheck { Command 'rimod 001EB726' }
}
