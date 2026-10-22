#requires -Version 7.2
param(
 [Parameter(Mandatory)][ValidateRange(1,4294967295)][uint32]$Door,
 [float[]]$Path,
 [float]$Z,
 [ValidateSet('Breathable','Docked')][string]$Check='Breathable',
 [Parameter(Mandatory)][ValidateRange(1,4294967295)][uint32]$ExpectedCell,
 [switch]$TravelOnly,
 [switch]$Reload,
 [switch]$NativePath
)
$ErrorActionPreference='Stop'
$papyrusDoor=[BitConverter]::ToInt32([BitConverter]::GetBytes($Door),0)
if(!$TravelOnly -and $Path.Count -ne 4){throw 'Path needs start X/Y and end X/Y from an inspected layout.'}
if(!$TravelOnly -and !$PSBoundParameters.ContainsKey('Z')){throw 'Approach requires the inspected floor height.'}
$repo=[IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../..'))
$null=. (Join-Path $repo 'tools/Test-Companion.ps1') -Action Status
$lock=[IO.File]::Open((Join-Path $script:HarnessRoot 'state/runner.lock'),'OpenOrCreate','ReadWrite','None')
$log=Join-Path $script:Run.logs 'Suit Protocol.log'
$pap=Join-Path $script:GameDocuments 'Logs/Script/Papyrus.0.log'
$attempt=Get-Date -Format 'HHmmss'
$result=@{outcome='running';door=$Door;path=$Path;z=$Z;check=$Check;travelOnly=[bool]$TravelOnly;reload=[bool]$Reload;nativePath=[bool]$NativePath;checks=@()}
function Since([string]$file,[int]$n) {@(Get-Content $file|Select-Object -Skip $n)-join "`n"}
function Command([string]$s) {
 $null=Wait-Observed 'fresh background ship fixture' {Get-GameState} {param($v) $v.loaded -and !$v.snapshotStale -and $v.menus.Count -eq 0} 30
 $null=Invoke-ConsoleCommand $s
}
function Dump {
 $n=@(Get-Content $log).Count
 Command 'cgf "SuitProtocolNative.DebugDumpProtocol"'
 Command 'cgf "SuitProtocolNative.DebugDumpCompanion"'
 Wait-Observed 'ship protocol dump' {Since $log $n} {param($s) $s -match '\[EnvironmentProbe\] safeAirlockInterior=' -and $s -match '\[Follower\] state='} 8
}
function Unsealed {
 $null=Wait-Observed 'both actors unsealed' {Dump} {param($s)
  $s -match 'state phase=UNSEALED stable=UNSEALED desired=UNSEALED.*active=false' -and
  $s -match '\[Companion 00005986\] phase=0 desired=0 scene=0 hold=0 loaded=true fitted=true reconcile=false releasing=false automatic=true'
 } 40
}
function Sample {
 $n=@(Get-Content $pap).Count
 Command 'cgf "SuitProtocolShipTest.Sample"'
 Wait-Observed 'ship sample' {Since $pap $n} {param($s) $s -match '\[SuitShipCompanion\] cell='} 8
}
function Record([string]$s) {$result.checks+=$s;Write-Host ('PASS: '+$s)}
function Assert-ShipFixture([string]$sample,[string]$cell,[string]$kind) {
 # The current ship must be the home ship, not the station we just visited.
 $homeShipPattern='currentShip=\[SpaceshipReference <[^\r\n]*?\((?<ship>[0-9A-F]{8})\)>\] home=\[SpaceshipReference <[^\r\n]*?\(\k<ship>\)>\] furniture=None'
 if($sample -notmatch ('\[SuitShipTest\] cell=.*\('+$cell+'\)>\] '+$homeShipPattern)){throw 'Begin standing inside the home ship.'}
 if($sample -notmatch ('\[SuitShipCompanion\] cell=.*\('+$cell+'\)>\] ship=.*loaded=true')){throw 'The loaded companion must begin in the same ship cell.'}
 if($kind -eq 'Breathable' -and $sample -notmatch 'landed=true docked=false'){throw 'Ship is not landed.'}
 if($kind -eq 'Docked' -and $sample -notmatch 'landed=false docked=true'){throw 'Ship is not docked.'}
}
function Assert-HatchDestination([string]$inspection,[string]$door,[string]$source,[string]$destination) {
 $reference='\[SuitDepartureTest\] ref=\[[^\r\n]*?\('+$door+'\)>\] cell=\[Cell <[^\r\n]*?\('+$source+'\)>\] target=\[Cell <[^\r\n]*?\('+$destination+'\)>\] locked=false inaccessible=false disabled=false'
 if($inspection -notmatch $reference){throw 'The inspected hatch must be accessible in the source cell and lead to the expected destination.'}
}
function Assert-NoSealing([string]$events) {
 if($events -match 'anticipation started|OSF scene .*stowed_to_head.*actor=(00000014|00005986)|\[Cockpit\].*sealed'){throw 'Safe hatch approach/travel triggered sealing.'}
}
function ReloadHere([string]$label) {
 $cell=(Get-GameState).cellFormId
 $save='SPShip'+[guid]::NewGuid().ToString('N')
 Command ('save '+$save)
 $null=Wait-Observed 'private ship save and sidecar' {
  @(Get-ChildItem -LiteralPath $script:SaveRoot -Filter ($save+'.*')|Select-Object Name,Extension,Length)
 } {param($files)
  @($files|Where-Object {$_.Extension -eq '.sfs' -and $_.Length -gt 0}).Count -eq 1 -and
  @($files|Where-Object {$_.Extension -eq '.osf' -and $_.Length -gt 0}).Count -eq 1
 } 15
 $line=@(Get-Content $log).Count
 Command ('load '+$save)
 $null=Wait-Observed 'follower ownership restored from ship save' {Since $log $line} {param($s) $s -match 'restored automatic follower session'} 40
 $null=Wait-Observed 'fresh ship reload destination' {Get-GameState} {param($s) $s.loaded -and !$s.snapshotStale -and $s.cellFormId -eq $cell} 30
 Unsealed
 $s=Sample
 if($s -notmatch ('\[SuitShipCompanion\] cell=.*\('+('{0:X8}' -f $cell)+'\)')){throw 'Reload separated the companion from the saved cell.'}
 if((Dump) -notmatch '\[DepartureDump\].*armed=false active=false'){throw 'Reload retained stale departure intent.'}
 $events=Since $log $line
 $result[$label+'Reload']=@{save=$save;cell=('{0:X8}' -f $cell);sample=$s;evidence=$events}
 Assert-NoSealing $events
 Record ($Check+' '+$label+' reload restores both actors unsealed and clears departure intent.')
}
try {
 Copy-Item -LiteralPath $PSCommandPath -Destination (Join-Path $script:Run.path ($attempt+'-Run-SafeShipHatch.ps1'))
 $result.before=Sample
 $source=(Get-GameState).cellFormId
 $sourceHex='{0:X8}' -f $source
 Assert-ShipFixture $result.before $sourceHex $Check
 $p=@(Get-Content $pap).Count
 Command ('cgf "SuitProtocolDepartureTest.Inspect" '+$papyrusDoor)
 $result.doorEvidence=Wait-Observed 'door inspection' {Since $pap $p} {param($s) $s -match 'door xyz='} 8
 Assert-HatchDestination $result.doorEvidence ('{0:X8}' -f $Door) $sourceHex ('{0:X8}' -f $ExpectedCell)
 Unsealed
 $n=@(Get-Content $log).Count
 if(!$TravelOnly) {
 Command ('player.setpos x '+$Path[0])
 Command ('player.setpos y '+$Path[1])
 Command ('player.setpos z '+$Z)
 # Deliberately face against the sampled movement vector.
 $yaw=([Math]::Atan2($Path[2]-$Path[0],$Path[3]-$Path[1])*180/[Math]::PI+180)%360
 Command ('player.setangle z '+$yaw)
 Unsealed
 $n=@(Get-Content $log).Count
 $p=@(Get-Content $pap).Count
 if($NativePath){Command ('cgf "SuitProtocolCockpitTest.Path" '+($Path -join ' ')+' '+$Z+' 3.5')}
 else{Command ('cgf "SuitProtocolApproachProbe.Path" '+($Path -join ' ')+' '+$Z+' 3.5 "safe-ship-'+$Check+'" '+$papyrusDoor)}
 $timer=[Diagnostics.Stopwatch]::StartNew()
 $samples=@()
 do {
  $samples+=Get-GameState
  if($NativePath){
   $progress=Since $log $n
   if($progress -match '\[ApproachTest\] (rejected|cancelled)'){throw 'Native fixture path rejected or cancelled.'}
   if($progress -match '\[ApproachTest\] done'){break}
  } elseif((Since $pap $p) -match ('\[SuitPath\] done=safe-ship-'+$Check)){break}
  if($timer.Elapsed.TotalSeconds -gt 15){throw 'Directed approach did not complete.'}
  Start-Sleep -Milliseconds 200
 } while($true)
 $result.positionSamples=$samples
 $null=Wait-Observed 'clear hatch approach' {
  $c=@(Get-Content $pap).Count
  Command ('cgf "SuitProtocolApproachProbe.Clearance" '+$papyrusDoor)
  Wait-Observed 'fresh clearance sample' {Since $pap $c} {param($s) $s -match '\[SuitDoorPoint\]'} 5
 } {param($s) $s -match '\[SuitDoorPoint\].*clear=true'} 8
 $doorHex='{0:X8}' -f $Door
 $null=Wait-Observed 'approach armed without anticipation' {Dump} {param($s) $s -match ('\[DepartureDump\] nearby='+$doorHex+'.*armed=true active=false')} 10
 $expected=if($Check -eq 'Breathable'){'BREATHABLE'}else{'UNKNOWN'}
 $report=Wait-Observed 'fresh actual hatch destination report' {Since $log $n} {param($s) $s -match ('\[Departure\] door='+$doorHex+' .*environment='+$expected)} 10
 $result.approachEvidence=$report
 Unsealed
 Record ($Check+' clear directed approach arms without sealing either actor, while facing away.')
 }
 if($Reload){ReloadHere 'beforeTravel'}
 Command ('cgf "SuitProtocolAirlockTest.ActivateDoor" '+$papyrusDoor)
 $null=Wait-Observed 'actual hatch arrival' {Get-GameState} {param($s) $s.loaded -and !$s.snapshotStale -and $s.cellFormId -ne $source -and $s.cellFormId -eq $ExpectedCell} 40
 Unsealed
 $null=Wait-Observed 'safe native arrival and completed fade' {Dump} {param($s) $s -match 'availability=AVAILABLE blocker=NONE' -and $s -match 'policy=UNSEALED canHide=true forceHide=false'} 25
 Start-Sleep -Seconds 3
 Unsealed
 $events=Since $log $n
 Assert-NoSealing $events
 $result.events=$events
 $result.after=Sample
 $arrival=(Get-GameState).cellFormId
 $arrivalHex='{0:X8}' -f $arrival
 if($result.after -notmatch ('\[SuitShipCompanion\] cell=.*\('+$arrivalHex+'\)')){throw 'The companion did not arrive in the player destination.'}
 $result.sourceCell=$sourceHex
 $result.arrivalCell=$arrivalHex
 Record ($Check+' actual hatch travel retains both actors unsealed.')
 if($Reload){ReloadHere 'afterTravel'}
 $null=Save-Capture ($attempt+'-safe-hatch-'+$Check)
 $result.outcome='passed'
} catch {$result.outcome='failed';$result.error=$_.Exception.Message;throw}
finally {
 try {
 Write-JsonFile (Join-Path $script:Run.path ($attempt+'-safe-hatch-'+$Check+'.json')) $result
 Add-Evidence 'safe-ship-hatch' $result.outcome $result
 } finally { $lock.Dispose() }
}
