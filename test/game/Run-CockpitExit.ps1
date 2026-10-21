#requires -Version 7.2
param([Parameter(Mandatory)][uint32]$Seat)
$ErrorActionPreference='Stop'
$repo=[IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../..'))
$null=. (Join-Path $repo 'tools/Test-Companion.ps1') -Action Status
$lock=[IO.File]::Open((Join-Path $script:HarnessRoot 'state/runner.lock'),'OpenOrCreate','ReadWrite','None')
$log=Join-Path $script:Run.logs 'Suit Protocol.log'
$pap=Join-Path $script:GameDocuments 'Logs/Script/Papyrus.0.log'
$attempt=Get-Date -Format 'HHmmss'
$result=@{outcome='running';seat=$Seat;checks=@();fixture='Landed Frontier on Chawla; native cockpit events, no physical input'}
function Since([string]$file,[int]$n) {@(Get-Content $file|Select-Object -Skip $n)-join "`n"}
function Command([string]$s) {
 $null=Wait-Observed 'fresh background cockpit fixture' {Get-GameState} {param($v) $v.loaded -and !$v.snapshotStale} 30
 $null=Invoke-ConsoleCommand $s
}
function Dump {
 $n=@(Get-Content $log).Count
 Command 'cgf "SuitProtocolNative.DebugDumpProtocol"'
 Wait-Observed 'cockpit protocol dump' {Since $log $n} {param($s) $s -match '\[EnvironmentProbe\] safeAirlockInterior='} 8
}
function Stable([string]$phase) {
 $null=Wait-Observed ('cockpit player stable '+$phase) {Dump} {param($s) $s -match ('state phase='+$phase+' stable='+$phase+' desired='+$phase+'.*active=false')} 40
}
function Sample {
 $n=@(Get-Content $pap).Count
 Command 'cgf "SuitProtocolShipTest.Sample"'
 Wait-Observed 'cockpit furniture sample' {Since $pap $n} {param($s) $s -match '\[SuitShipTest\] cell='} 8
}
function Sit {
 $n=@(Get-Content $pap).Count
 Command ('cgf "SuitProtocolCockpitTest.Sit" '+$Seat)
 $null=Wait-Observed 'pilot chair seated' {Since $pap $n} {param($s) $s -match 'furniture=\[pilotseatfurniturescript'} 15
 if((Dump) -notmatch 'blocker=FURNITURE'){throw 'Pilot furniture was not observed by runtime.'}
}
function Record([string]$s) {$result.checks+=$s; Write-Host ('PASS: '+$s)}
try {
 Copy-Item -LiteralPath $PSCommandPath -Destination (Join-Path $script:Run.path ($attempt+'-Run-CockpitExit.ps1'))
 $source=(Get-GameState).cellFormId
 if((Sample) -notmatch 'currentShip=\[SpaceshipReference'){throw 'Start inside the landed ship.'}
 Stable 'UNSEALED'
 Sit
 $n=@(Get-Content $log).Count
 Start-Sleep -Seconds 2
 Stable 'UNSEALED'
 if((Since $log $n) -match '\[Cockpit\] Exit Ship accepted=true'){throw 'Seated idle triggered departure.'}
 Record 'Sitting in the pilot chair stays unsealed.'
 $null=Save-Capture ($attempt+'-cockpit-idle')
 Command 'cgf "SuitProtocolCockpitTest.Dispatch" 2'
 $null=Wait-Observed 'native Get Up dispatch' {Since $log $n} {param($s) $s -match 'dispatching Get Up'} 8
 $null=Wait-Observed 'Get Up completed' {Sample} {param($s) $s -match 'furniture=None'} 20
 Stable 'UNSEALED'
 if((Get-GameState).cellFormId -ne $source -or (Since $log $n) -match '\[Cockpit\] Exit Ship accepted=true|OSF scene .*stowed_to_head.*actor=00000014'){throw 'Get Up triggered departure or sealing.'}
 Record 'Get Up leaves the player in the cabin without sealing.'
 Sit
 $n=@(Get-Content $log).Count
 Command 'cgf "SuitProtocolCockpitTest.Dispatch" 1'
 $s=Wait-Observed 'cockpit instant seal' {Since $log $n} {param($v) $v -match '\[Cockpit\] committed instant seal for Exit Ship; visual=true'} 15
 $result.exitEvidence=$s
 $null=Wait-Observed 'cockpit travel completed' {Get-GameState} {param($v) $v.loaded -and !$v.snapshotStale -and $v.cellFormId -ne $source} 30
 Stable 'SEALED'
 if((Since $log $n) -match 'OSF scene .*stowed_to_head.*actor=00000014'){throw 'Cockpit departure started a late helmet animation.'}
 Record 'Exit Ship to exposed ground seals instantly without a seated or late arrival animation.'
 $null=Wait-Observed 'arrival fade completed' {Dump} {param($v) $v -match 'availability=AVAILABLE blocker=NONE'} 20
 $null=Save-Capture ($attempt+'-cockpit-arrival')
 Command 'cgf "SuitProtocolShipTest.Board"'
 $null=Wait-Observed 'return from cockpit departure' {Get-GameState} {param($v) $v.loaded -and !$v.snapshotStale -and $v.cellFormId -eq $source} 40
 Stable 'UNSEALED'
 Record 'Boarding again restores ordinary indoor removal.'
 $result.outcome='passed'
} catch {$result.outcome='failed';$result.error=$_.Exception.Message;throw}
finally {
 Write-JsonFile (Join-Path $script:Run.path ($attempt+'-cockpit-exit.json')) $result
 Add-Evidence 'cockpit-exit' $result.outcome $result
 $lock.Dispose()
}
