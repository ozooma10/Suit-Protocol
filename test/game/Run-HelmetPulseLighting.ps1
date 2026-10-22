#requires -Version 7.2
[CmdletBinding()]
param()
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'Harness.ps1') > $null
. (Join-Path $script:HarnessRoot 'scenarios/IntimacyAudioCapture.ps1')
$script:AudioRecording = $null
Start-SuitCheck -Name 'helmet-pulse-lighting' -SourcePath $PSCommandPath -RequireAutomatic -RequireCell 0x2BE3A9
try {
    Command 'coc CityNewAtlantisLodgeInt'
    $null = Wait-Cell 0x6BB29
    foreach ($view in @('lodge', 'exterior')) {
        if ($view -eq 'exterior') {
            Command '0006BB50.activate player'
            $null = Wait-Cell 0x6BB29 -Different
        }
        Command @('cgf "Game.ForceFirstPerson"', 'player.setav 000B120B 1')
        $null = Wait-PlayerSettled UNSEALED
        Command @() 3
        $null = Start-AudioRecording ($attempt + '-pulse-' + $view)
        $line = Get-LogMark
        Command @() 1
        Command 'cgf "SuitProtocolNative.RequestState" true 1 50 1' 2
        $null = Wait-PlayerSettled SEALED
        Command 'cgf "SuitProtocolNative.RequestState" false 1 50 1' 3
        $null = Wait-PlayerSettled UNSEALED
        Stop-AudioRecording
        $tail = Since $line
        if ([regex]::Matches($tail, '\[HelmetPulse\] start strength=').Count -ne 2 -or
            [regex]::Matches($tail, '\[HelmetPulse\] stopped').Count -ne 2) {
            throw "$view expected two completed pulses."
        }
        Record $view $line
    }
} catch { Set-SuitCheckFailure $_; throw }
finally {
    if ($script:AudioRecording) { Stop-AudioRecording }
    Complete-SuitCheck
}
