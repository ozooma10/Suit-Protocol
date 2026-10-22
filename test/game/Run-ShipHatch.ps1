#requires -Version 7.2
param([Parameter(Mandatory)][uint32]$Door)
$ErrorActionPreference='Stop'
. (Join-Path $PSScriptRoot 'Harness.ps1')
Start-SuitCheck -Name 'ship-hatch' -FreshSeconds 30 -Details @{door=$Door;fixture='Landed Frontier, hab approach to landing-bay hatch'} -SourcePath $PSCommandPath
function Dump { Get-Dump Protocol }
function Stable([string]$phase) { $null = Wait-PlayerSettled $phase -Timeout 45 }

function Reset {
 Command 'cgf "SuitProtocolDepartureTest.Point" -0.773436 0.211425 -1.05 "ship-reset"'
 Start-Sleep -Seconds 2
 Command 'cgf "SuitProtocolNative.ForceReconciliation"'
 Stable 'UNSEALED'
}
function Clearance { if ((Get-Clearance $Door) -notmatch 'clear=true') { throw 'Ship negative control has blocked clearance.' } }
function Path([string]$label,[string]$xy) {
 $n=(Get-LogMark $pap)
 Command ('cgf "SuitProtocolApproachProbe.Path" '+$xy+' -1.05 3.5 "'+$label+'" '+(ConvertTo-PapyrusInt $Door))
 Wait-Trajectory $label $n -Timeout 15
}
try {
 $n=(Get-LogMark $pap)
 Command ('cgf "SuitProtocolDepartureTest.Inspect" '+(ConvertTo-PapyrusInt $Door))
 $s=Wait-Observed 'Frontier hatch geometry' {Since $n -File $pap} {param($v) $v -match 'door xyz='} 10
 # These trajectories are calibrated to the Frontier hab, not arbitrary ships.
 if($s -notmatch 'door xyz=-0\.77343\d,-4\.78857\d,-1\.250000'){throw 'Unrecognized hatch layout; do not apply Frontier trajectories.'}
 $source=(Get-GameState).cellFormId
 Reset
 Command 'player.setangle z 0'
 $n=(Get-LogMark $log)
 Start-Sleep -Seconds 3
 if((Dump) -notmatch '\[DepartureDump\].*armed=false active=false'){throw 'Idle ship proximity armed intent.'}
 Record 'Standing in the ship near its hatch does not arm departure.'
 # Cross the hatch line at a 2 m offset; do not approach the doorway.
 Path 'ship-pass-by' '-1.7 -2.788575 0.5 -2.788575'
 Clearance
 Stable 'UNSEALED'
 if((Since $n -File $log) -match 'player anticipation started|OSF scene .*stowed_to_head.*actor=00000014'){throw 'Ship pass-by started sealing.'}
 Record 'Lateral ship-hatch pass-by stays unsealed.'
 Reset
 $n=(Get-LogMark $log)
 Path 'ship-approach-camera-away' '-0.773436 0.211425 -0.773436 -2.788575'
 $null=Wait-Observed 'ship hatch confirmed exposure' {Since $n -File $log} {param($s) $s -match '\[Departure\] door=.*environment=EXPOSED' -and $s -match '\[Departure\] player anticipation started'} 10
 Stable 'SEALED'
 if((Get-GameState).cellFormId -ne $source){throw 'Sealing was observed after leaving the ship.'}
 Record 'Approach with camera facing away completes sealing inside the ship before activation.'
 $n=(Get-LogMark $log)
 Command ('cgf "SuitProtocolAirlockTest.ActivateDoor" '+(ConvertTo-PapyrusInt $Door))
 $null=Wait-Cell $source -Timeout 40 -Different
 Stable 'SEALED'
 if((Since $n -File $log) -match 'OSF scene .*head_to_stowed.*actor=00000014'){throw 'Ship travel incorrectly removed the helmet.'}
 Record 'Actual hatch travel retains the sealed helmet in the exposed exterior.'
 Command 'cgf "SuitProtocolShipTest.Board"'
 $null=Wait-Cell $source -Timeout 40
 Stable 'UNSEALED'
 Record 'Boarding the breathable ship restores normal animated removal.'
 $result.outcome='passed'
} catch { Set-SuitCheckFailure $_; throw } finally {
    Complete-SuitCheck
}
