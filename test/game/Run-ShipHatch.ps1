#requires -Version 7.2
param([Parameter(Mandatory)][uint32]$Door)
$ErrorActionPreference='Stop'
$repo=[IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../..'))
$null=. (Join-Path $repo 'tools/Test-Companion.ps1') -Action Status
$lock=[IO.File]::Open((Join-Path $script:HarnessRoot 'state/runner.lock'),'OpenOrCreate','ReadWrite','None')
$log=Join-Path $script:Run.logs 'Suit Protocol.log'
$pap=Join-Path $script:GameDocuments 'Logs/Script/Papyrus.0.log'
$attempt=Get-Date -Format 'HHmmss'
$result=@{outcome='running';door=$Door;checks=@();fixture='Landed Frontier, hab approach to landing-bay hatch'}
function Since([string]$file,[int]$n) {@(Get-Content $file|Select-Object -Skip $n)-join "`n"}
function Command([string]$s) {
 $null=Wait-Observed 'fresh background ship fixture' {Get-GameState} {param($v) $v.loaded -and !$v.snapshotStale -and $v.menus.Count -eq 0} 30
 $null=Invoke-ConsoleCommand $s
}
function Dump {
 $n=@(Get-Content $log).Count
 Command 'cgf "SuitProtocolNative.DebugDumpProtocol"'
 Wait-Observed 'ship protocol dump' {Since $log $n} {param($s) $s -match '\[EnvironmentProbe\] safeAirlockInterior='} 8
}
function Stable([string]$phase) {
 $null=Wait-Observed ('ship player stable '+$phase) {Dump} {param($s) $s -match ('state phase='+$phase+' stable='+$phase+' desired='+$phase+'.*active=false')} 40
}
function Record([string]$s) {$result.checks+=$s; Write-Host ('PASS: '+$s)}
function Reset {
 Command 'cgf "SuitProtocolDepartureTest.Point" -0.773436 0.211425 -1.05 "ship-reset"'
 Start-Sleep -Seconds 2
 Command 'cgf "SuitProtocolNative.ForceReconciliation"'
 Stable 'UNSEALED'
}
function Clearance {
 $n=@(Get-Content $pap).Count
 Command ('cgf "SuitProtocolApproachProbe.Clearance" '+$Door)
 $s=Wait-Observed 'ship hatch clearance' {Since $pap $n} {param($v) $v -match '\[SuitDoorPoint\]'} 8
 if($s -notmatch 'clear=true'){throw 'Ship negative control has blocked clearance.'}
}
function Path([string]$label,[string]$xy) {
 $n=@(Get-Content $pap).Count
 Command ('cgf "SuitProtocolApproachProbe.Path" '+$xy+' -1.05 3.5 "'+$label+'" '+$Door)
 $timer=[Diagnostics.Stopwatch]::StartNew(); $samples=@()
 do {
  $samples+=Get-GameState
  if((Since $pap $n) -match ('\[SuitPath\] done='+[regex]::Escape($label))){break}
  if($timer.Elapsed.TotalSeconds -gt 15){throw ('Ship path timed out: '+$label)}
  Start-Sleep -Milliseconds 200
 } while($true)
 Write-JsonFile (Join-Path $script:Run.path ($attempt+'-'+$label+'-positions.json')) $samples
}
try {
 Copy-Item -LiteralPath $PSCommandPath -Destination (Join-Path $script:Run.path ($attempt+'-Run-ShipHatch.ps1'))
 $n=@(Get-Content $pap).Count
 Command ('cgf "SuitProtocolDepartureTest.Inspect" '+$Door)
 $s=Wait-Observed 'Frontier hatch geometry' {Since $pap $n} {param($v) $v -match 'door xyz='} 10
 # These trajectories are calibrated to the Frontier hab, not arbitrary ships.
 if($s -notmatch 'door xyz=-0\.77343\d,-4\.78857\d,-1\.250000'){throw 'Unrecognized hatch layout; do not apply Frontier trajectories.'}
 $source=(Get-GameState).cellFormId
 Reset
 Command 'player.setangle z 0'
 $n=@(Get-Content $log).Count
 Start-Sleep -Seconds 3
 if((Dump) -notmatch '\[DepartureDump\].*armed=false active=false'){throw 'Idle ship proximity armed intent.'}
 Record 'Standing in the ship near its hatch does not arm departure.'
 # Cross the hatch line at a 2 m offset; do not approach the doorway.
 Path 'ship-pass-by' '-1.7 -2.788575 0.5 -2.788575'
 Clearance
 Stable 'UNSEALED'
 if((Since $log $n) -match 'player anticipation started|OSF scene .*stowed_to_head.*actor=00000014'){throw 'Ship pass-by started sealing.'}
 Record 'Lateral ship-hatch pass-by stays unsealed.'
 Reset
 $n=@(Get-Content $log).Count
 Path 'ship-approach-camera-away' '-0.773436 0.211425 -0.773436 -2.788575'
 $null=Wait-Observed 'ship hatch confirmed exposure' {Since $log $n} {param($s) $s -match '\[Departure\] door=.*environment=EXPOSED' -and $s -match '\[Departure\] player anticipation started'} 10
 Stable 'SEALED'
 if((Get-GameState).cellFormId -ne $source){throw 'Sealing was observed after leaving the ship.'}
 Record 'Approach with camera facing away completes sealing inside the ship before activation.'
 $n=@(Get-Content $log).Count
 Command ('cgf "SuitProtocolAirlockTest.ActivateDoor" '+$Door)
 $null=Wait-Observed 'actual ship exit' {Get-GameState} {param($s) $s.loaded -and !$s.snapshotStale -and $s.cellFormId -ne $source -and $s.menus.Count -eq 0} 40
 Stable 'SEALED'
 if((Since $log $n) -match 'OSF scene .*head_to_stowed.*actor=00000014'){throw 'Ship travel incorrectly removed the helmet.'}
 Record 'Actual hatch travel retains the sealed helmet in the exposed exterior.'
 Command 'cgf "SuitProtocolShipTest.Board"'
 $null=Wait-Observed 'actual return to ship' {Get-GameState} {param($s) $s.loaded -and !$s.snapshotStale -and $s.cellFormId -eq $source -and $s.menus.Count -eq 0} 40
 Stable 'UNSEALED'
 Record 'Boarding the breathable ship restores normal animated removal.'
 $result.outcome='passed'
} catch {$result.outcome='failed';$result.error=$_.Exception.Message;throw}
finally {
 Write-JsonFile (Join-Path $script:Run.path ($attempt+'-ship-hatch.json')) $result
 Add-Evidence 'ship-hatch' $result.outcome $result
 $lock.Dispose()
}
