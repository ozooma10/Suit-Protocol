#requires -Version 7.2
param([ValidateSet('Control','PassBy','Wall','All')][string]$Check='All',[switch]$NativePath)
$ErrorActionPreference='Stop'
$repo=[IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../..'))
$null=. (Join-Path $repo 'tools/Test-Companion.ps1') -Action Status
$lock=[IO.File]::Open((Join-Path $script:HarnessRoot 'state/runner.lock'),'OpenOrCreate','ReadWrite','None')
$log=Join-Path $script:Run.logs 'Suit Protocol.log'
$pap=Join-Path $script:GameDocuments 'Logs/Script/Papyrus.0.log'
$attempt=Get-Date -Format 'HHmmss'
$result=@{outcome='running';check=$Check;nativePath=[bool]$NativePath;checks=@();paths=@();wall=0}
function Command([string]$s) {
 $null=Wait-Observed 'fresh gameplay before departure check' {Get-GameState} {param($v) $v.loaded -and -not $v.snapshotStale -and $v.menus.Count -eq 0} 40
 $null=Invoke-ConsoleCommand $s
}
function Since([string]$file,[int]$n) {@(Get-Content $file|Select-Object -Skip $n)-join "`n"}
function Dump {
 $n=@(Get-Content $log).Count
 Command 'cgf "SuitProtocolNative.DebugDumpProtocol"'
 Wait-Observed 'protocol dump completed' {Since $log $n} {param($s) $s -match '\[EnvironmentProbe\] ship inSpace='} 8
}
function Stable([string]$phase) {
 $null=Wait-Observed ('player stable '+$phase) {Dump} {param($s) $s -match ('state phase='+$phase+' stable='+$phase+' desired='+$phase+'.*active=false')} 45
}
function Record([string]$s) {$result.checks+= $s; Write-Host ('PASS: '+$s)}
function Point([string]$label,[string]$xyz) {
 $n=@(Get-Content $pap).Count
 Command ('cgf "SuitProtocolDepartureTest.Point" '+$xyz+' "'+$label+'"')
 $null=Wait-Observed ('position '+$label) {Since $pap $n} {param($s) $s -match ('label='+[regex]::Escape($label)+' ')} 12
}
function Clearance([string]$label) {
 $n=@(Get-Content $pap).Count
 Command 'cgf "SuitProtocolApproachProbe.Clearance" 2833351'
 $s=Wait-Observed ('clearance '+$label) {Since $pap $n} {param($v) $v -match '\[SuitDoorPoint\]'} 12
 Add-Evidence 'departure-clearance' $label $s
 return $s -match '\[SuitDoorPoint\] node=true clear=true'
}
function Path([string]$label,[string]$xy) {
 $n=@(Get-Content $pap).Count
 $line=@(Get-Content $log).Count
 if($NativePath){Command ('cgf "SuitProtocolCockpitTest.Path" '+$xy+' -20.9895 3.5')}
 else{Command ('cgf "SuitProtocolApproachProbe.Path" '+$xy+' -20.9895 3.5 "'+$label+'"')}
 $timer=[Diagnostics.Stopwatch]::StartNew(); $samples=@()
 do {
  $state=Get-GameState
  $samples+=@{elapsed=$timer.Elapsed.TotalSeconds;state=$state}
  if (-not $state.snapshotStale) {Command 'cgf "SuitProtocolNative.DebugDumpProtocol"'}
  if($NativePath){
   $progress=Since $log $line
   if($progress -match '\[ApproachTest\] (rejected|cancelled)'){throw 'Native fixture path rejected or cancelled.'}
   if($progress -match '\[ApproachTest\] done'){break}
  } elseif ((Since $pap $n) -match ('\[SuitPath\] done='+[regex]::Escape($label))) {break}
  if($timer.Elapsed.TotalSeconds -gt 20){throw ('Path timed out: '+$label)}
  Start-Sleep -Milliseconds 150
 } while($true)
 Write-JsonFile (Join-Path $script:Run.path ($attempt+'-'+$label+'-positions.json')) $samples
 $result.paths+= $label
}
function ResetApproach {
 Point 'reset' '-34.3883 -22.7065 -20.9895'
 Start-Sleep -Milliseconds 1200
 # Fixture repositioning can leave an idle presentation in RECONCILING.
 # Adopt the observed baseline before starting a measured test interval.
 Command 'cgf "SuitProtocolNative.ForceReconciliation"'
 Stable 'UNSEALED'
}
function Approach([string]$label) {Path $label '-34.3883 -22.7065 -36.5096 -20.5852'}
function Negative([int]$n,[string]$label) {
 Start-Sleep -Seconds 5
 $s=Dump
 if($s -notmatch '\[DepartureDump\].*active=false'){throw ($label+' has active departure intent')}
 Stable 'UNSEALED'
 if((Since $log $n) -match 'player anticipation started|OSF scene .*stowed_to_head.*actor=00000014'){throw ($label+' started sealing')}
}
try {
 Copy-Item -LiteralPath $PSCommandPath -Destination (Join-Path $script:Run.path ($attempt+'-Run-DepartureApproach.ps1'))
 if($Check -in @('All','Control')) {
  ResetApproach
  Command 'player.setangle z 135'
  Command 'cgf "Game.ForceFirstPerson"'
  $null=Wait-Observed 'authored-point clearance after positioning' {Clearance 'clear-camera-away'} {param($v) $v} 15
  $null=Save-Capture ($attempt+'-camera-away-before-approach')
  $n=@(Get-Content $log).Count
  Approach 'clear-away'
  $null=Wait-Observed 'approach without aiming activated departure' {Dump} {param($s) $s -match '\[DepartureDump\].*armed=true active=true'} 25
  Stable 'SEALED'
  if((Since $log $n) -notmatch 'OSF scene .*stowed_to_head.*actor=00000014'){throw 'No player sealing animation observed.'}
  $null=Save-Capture ($attempt+'-clear-away-sealed')
  Record 'clear approach with camera facing away starts sealing'
 }
 if($Check -in @('All','PassBy')) {
  ResetApproach
  Point 'pass-start' '-37.2167 -21.9994 -20.9895'
  $null=Wait-Observed 'clear pass-by start' {Clearance 'pass-start'} {param($v) $v} 15
  $n=@(Get-Content $log).Count
  Path 'pass-by' '-37.2167 -21.9994 -35.0954 -19.8781'
  Negative $n 'pass-by'
  if((Since $log $n) -match '\[DepartureDump\].*armed=true'){throw 'Lateral pass-by armed an approach.'}
  $null=Wait-Observed 'clear pass-by end' {Clearance 'pass-end'} {param($v) $v} 15
  $null=Save-Capture ($attempt+'-pass-by-unsealed')
  Record 'clear lateral pass-by within three metres does not arm or seal'
 }
 if($Check -in @('All','Wall')) {
  ResetApproach
  $n=@(Get-Content $pap).Count
  Command 'cgf "SuitProtocolApproachProbe.Wall" -38.6309 -21.2923 -21.0 315.0'
  $s=Wait-Observed 'temporary wall created' {Since $pap $n} {param($v) $v -match '\[SuitWall\] form=(-?\d+)'} 15
  $result.wall=[uint32]([long]([regex]::Match($s,'\[SuitWall\] form=(-?\d+)').Groups[1].Value) -band 0xFFFFFFFFL)
  Write-JsonFile (Join-Path $script:Run.path 'temporary-wall.json') @{form=$result.wall;base='00016103'}
  Command 'player.setangle z 315'
  Start-Sleep -Seconds 1
  if(Clearance 'wall-start'){throw 'Fixture wall does not obstruct the ray; adjust its transform before accepting this case.'}
  $null=Save-Capture ($attempt+'-wall-obstruction')
  $n=@(Get-Content $log).Count
  Approach 'wall-approach'
  Negative $n 'wall-approach'
  $s=Dump
  if($s -notmatch '\[DepartureDump\].*armed=true active=false'){throw 'Wall case did not earn directed approach intent.'}
  if(Clearance 'wall-end'){throw 'Wall approach ended with a clear ray.'}
  Record 'direct approach blocked by a real wall stays unsealed'
  ResetApproach
  Command (('{0:X8}' -f $result.wall)+'.disable')
  Command (('{0:X8}' -f $result.wall)+'.markfordelete')
  $result.wall=0
  $null=Wait-Observed 'clearance after wall removal' {Clearance 'wall-removed'} {param($v) $v} 15
  Command 'player.setangle z 135'
  Approach 'clear-after-wall'
  $null=Wait-Observed 'clear approach works after wall removal' {Dump} {param($s) $s -match '\[DepartureDump\].*active=true'} 25
  Stable 'SEALED'
  Record 'removing wall restores no-aim approach sealing'
 }
 $result.outcome='passed'
} catch {
 $result.outcome='failed'; $result.error=$_.Exception.Message; throw
} finally {
 Copy-Item $pap (Join-Path $script:Run.path ($attempt+'-Papyrus.log'))
 Write-JsonFile (Join-Path $script:Run.path ($attempt+'-departure-approach.json')) $result
 $lock.Dispose()
}
