#requires -Version 7.2
param([Parameter(Mandatory)][string]$BenchDirectory)
$ErrorActionPreference = 'Stop'
$null = . (Join-Path $PSScriptRoot '../../tools/Test-Companion.ps1') -Action Status -BenchDirectory $BenchDirectory
. (Join-Path $PSScriptRoot 'Harness.ps1') -DefinitionsOnly
Start-SuitCheck -Name 'manual-exposure' -SourcePath $PSCommandPath -RequireAutomatic

function Set-PrivateMode([ValidateSet('manual','automatic')][string]$Mode) {
    Command ('cgf "OSFSettings.SetEnum" "osf.suit-protocol" "mode" "' + $Mode + '"')
    $null = Wait-Dump ('mode=' + $Mode.ToUpperInvariant()) -Timeout 12
}

$changedMode = $false
try {
    $result.candidate = Read-JsonFile (Join-Path $script:Run.path 'payload.json')
    $state = Get-GameState
    if ($state.cellFormId -ne 0x2B3DA2) {
        Command 'coc CityCydoniaMainLevel'
        $null = Wait-Cell 0x2B3DA2 -AllowMenus
    }
    Command 'cgf "Game.ForceThirdPerson"'
    $null = Wait-Dump 'breathable=true mode=AUTOMATIC'
    $null = Wait-PlayerSettled UNSEALED -NoPending
    $changedMode = $true
    Set-PrivateMode manual
    Record 'manual-unsealed-in-cydonia'

    $mark = Get-LogMark
    Command '002B3BC7.activate player'
    $null = Wait-Cell 0x2C7792 -AllowMenus
    $null = Wait-Dump 'breathable=false mode=MANUAL'
    $null = Wait-PlayerSettled SEALED -NoPending
    $null = Wait-Observed 'automatic exposure seal in Manual mode' { Since $mark } {
        param($s) $s -match "OSF scene 'suitprotocol.route.helmet.stowed_to_head(?:\.heller)?' -> handle 0x(?!00000000)[0-9a-f]+ actor=00000014"
    } 5
    Record 'manual-exposure-animates-seal'

    $mark = Get-LogMark
    Command 'cgf "SuitProtocolNative.RequestState" false 1 true'
    $null = Wait-Observed 'instant manual unseal rejected outside' { Since $mark } {
        param($s) $s -match '\[Command\] manual removal requires confirmed safe air'
    } 8
    $null = Wait-PlayerSettled SEALED -NoPending
    Record 'manual-unseal-refused-outside'

    Command '002DC7E0.activate player'
    $null = Wait-Cell 0x2B3DA2 -AllowMenus
    $null = Wait-Dump 'breathable=true mode=MANUAL'
    Command 'cgf "SuitProtocolNative.RequestState" false 1 true'
    $null = Wait-PlayerSettled UNSEALED -NoPending
    Record 'manual-unseal-accepted-after-return'
} catch { Set-SuitCheckFailure $_; throw } finally {
    Complete-SuitCheck -Cleanup { if ($changedMode) { Set-PrivateMode automatic } }
}
