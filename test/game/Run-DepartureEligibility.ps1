#requires -Version 7.2
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'Harness.ps1')
Start-SuitCheck -Name 'departure-eligibility' -SourcePath $PSCommandPath -RequireCell 0x2B3DA2 -RequireAutomatic
$mutated = $false
function Nearby([bool]$Expected) {
    $sample = Wait-Observed 'fresh door nomination' { Get-Dump } {
        param($s)
        $match = [regex]::Match($s, '\[DepartureDump\] nearby=([0-9A-F]{8})')
        $match.Success -and (($match.Groups[1].Value -eq '002B3BC7') -eq $Expected)
    } 8
    Write-SuitObservation 'door nomination' $sample
}
function Position([double]$Metres) {
    Command ('cgf "SuitProtocolDepartureTest.Position" ' + $Metres + ' 2833351')
    # Position is a latent Papyrus stimulus; verify the distance through the
    # subsequent fresh native scan, not its command receipt.
}
try {
    $mark = Get-LogMark $pap
    Command 'cgf "SuitProtocolDepartureTest.Inspect" 2833351'
    $sample = Wait-Observed 'unlocked enabled fixture door' { Since $mark -File $pap } {
        param($s) $s -match '\[SuitDepartureTest\] ref=.*locked=False.*disabled=False'
    } 8
    $mutated = $true
    # Use a known nonzero direction from the exit before changing range.
    Command 'cgf "SuitProtocolDepartureTest.Point" -34.3883 -22.7065 -20.9895 "eligibility-start"'
    Position 4
    Nearby $true
    Record 'nearby-unlocked-door'
    Position 7
    Nearby $false
    Record 'outside-six-metre-range'
    Position 4
    Nearby $true
    Command '002B3BC7.lock 100'
    Nearby $false
    Command '002B3BC7.unlock'
    Nearby $true
    Record 'lock-and-unlock-without-cell-change'
    Command '002B3BC7.disable'
    Nearby $false
    Command '002B3BC7.enable'
    Nearby $true
    Record 'disable-and-enable-without-cell-change'
    $result.outcome = 'passed'
} catch { Set-SuitCheckFailure $_; throw } finally {
    Complete-SuitCheck -Cleanup {
        if ($mutated) {
            Command @('002B3BC7.enable','002B3BC7.unlock')
            $p = $result.session.position
            Command ('cgf "SuitProtocolDepartureTest.Point" ' + $p.x + ' ' + $p.y + ' ' + $p.z + ' "eligibility-restored"')
        }
    }
}
