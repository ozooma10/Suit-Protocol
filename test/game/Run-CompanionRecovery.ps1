#requires -Version 7.2
param(
 [Parameter(Mandatory)][ValidateSet('CleanupRoster','PendingSave','DelayedArrival','ExpiredArrival','PendingArrivalSave')][string]$Check,
 [uint32]$Seat
)
$ErrorActionPreference='Stop'
if($Check -in @('DelayedArrival','ExpiredArrival','PendingArrivalSave') -and !$Seat){throw 'Arrival checks require the observed pilot seat.'}
$papyrusSeat=[BitConverter]::ToInt32([BitConverter]::GetBytes($Seat),0)
$repo=[IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../..'))
$null=. (Join-Path $repo 'tools/Test-Companion.ps1') -Action Status
if(!$script:Run.automaticCompanion -or !$script:Run.cockpitCandidate){throw 'Requires a private automatic cockpit candidate.'}
$lock=[IO.File]::Open((Join-Path $script:HarnessRoot 'state/runner.lock'),'OpenOrCreate','ReadWrite','None')
$log=Join-Path $script:Run.logs 'Suit Protocol.log'
$pap=Join-Path $script:GameDocuments 'Logs/Script/Papyrus.0.log'
$attempt=Get-Date -Format 'HHmmss'
$startLine=@(Get-Content $log).Count
$result=@{outcome='running';check=$Check;checks=@();sourceRevision=(git -C $repo rev-parse HEAD);stimulus='Private bounded fault timing; no physical input'}
function Since([int]$line){@(Get-Content $log|Select-Object -Skip $line)-join "`n"}
function Command([string]$s){$null=Invoke-ConsoleCommand $s}
function Dump {
 $n=@(Get-Content $log).Count
 Command 'cgf "SuitProtocolNative.DebugDumpCompanion"'
 Wait-Observed 'fresh companion diagnostics' {Since $n} {param($s) $s -match '\[Follower\] state='} 8
}
function State([string]$pattern){Wait-Observed $pattern {Dump} {param($s) $s -match $pattern} 35}
function Idle([int]$phase){
 $desired=if($phase -eq 2){1}else{0}
 $null=State ('\[Companion 00005986\] phase='+$phase+' desired='+$desired+' scene=0 hold=0 loaded=true fitted=true reconcile=false releasing=false automatic=true')
}
function Cell([uint32]$cell){
 $null=Wait-Observed 'fresh loaded destination' {Get-GameState} {param($s) $s.loaded -and !$s.snapshotStale -and $s.cellFormId -eq $cell -and $s.menus.Count -eq 0} 40
}
function Record([string]$s){$result.checks+=$s;Write-Host ('PASS: '+$s)}
function Sample {
 $p=@(Get-Content $pap).Count
 Command 'cgf "SuitProtocolShipTest.Sample"'
 Wait-Observed 'ship fixture sample' {@(Get-Content $pap|Select-Object -Skip $p)-join "`n"} {param($s) $s -match '\[SuitShipCompanion\] cell='} 8
}
function AssertCabin([string]$sample,[uint32]$source){
 $cell='{0:X8}' -f $source
 $homeShipPattern='currentShip=\[SpaceshipReference <[^\r\n]*?\((?<ship>[0-9A-F]{8})\)>\] home=\[SpaceshipReference <[^\r\n]*?\(\k<ship>\)>\] furniture=None'
 if($sample -notmatch ('\[SuitShipTest\] cell=.*\('+$cell+'\)>\] '+$homeShipPattern) -or
    $sample -notmatch ('\[SuitShipCompanion\] cell=.*\('+$cell+'\).*loaded=true')){throw 'Begin with both actors standing in the home ship cabin.'}
}
function SavePrivate {
 $name='SPRecovery'+[guid]::NewGuid().ToString('N')
 Command ('save '+$name)
 $null=Wait-Observed 'private recovery save and sidecar' {
  @(Get-ChildItem -LiteralPath $script:SaveRoot -Filter ($name+'.*')|Select-Object Name,Extension,Length)
 } {param($f) @($f|Where-Object {$_.Extension -eq '.sfs' -and $_.Length -gt 0}).Count -eq 1 -and @($f|Where-Object {$_.Extension -eq '.osf' -and $_.Length -gt 0}).Count -eq 1} 15
 $result.save=$name
 $name
}
try {
 Copy-Item -LiteralPath $PSCommandPath -Destination (Join-Path $script:Run.path ($attempt+'-Run-CompanionRecovery.ps1'))
 $result.session=Get-GameState
 if(!$result.session.loaded -or $result.session.snapshotStale){throw 'Recovery needs a fresh owned game.'}
 if((Get-Content -LiteralPath (Join-Path $script:Run.logs 'OSF Settings.log') -Raw) -notmatch [regex]::Escape($script:Run.settingsValues)){
  throw 'The live Settings provider did not confirm private values isolation.'
 }
 if($Check -eq 'CleanupRoster'){
  Command 'coc QASmoke'
  Cell 0x2BE3A9
  Command 'cgf "SuitProtocolFollowerTest.FollowSarah"'
  Command '00005986.moveto player 1.5 2 0'
  Idle 0
  $n=@(Get-Content $log).Count
  Command 'cgf "SuitProtocolCockpitTest.DelayCleanup" 8.0'
  $null=Wait-Observed 'private cleanup gate armed' {Since $n} {param($s) $s -match 'cleanup completion delayed for 8.000s'} 8
  Command '00005986.setav B120E 1'
  $null=State '\[Companion 00005986\].*releasing=true'
  if((Since $n) -notmatch 'releasing: suit unavailable, hidden by native policy, or externally changed'){throw 'A real native presentation conflict did not start cleanup.'}
  Command 'cgf "SuitProtocolCockpitTest.DelayFollowerReports" 12.0'
  $null=State '\[Follower\] state=3 actor=00000000 target=00000000'
  $released=State 'no live session; saved binding 00000000'
  if($released -notmatch '\[Follower\] state=3'){throw 'Cleanup did not complete during roster unavailability.'}
  Command '00005986.setav B120E 0'
  $null=Wait-Observed 'natural reports resumed' {Since $n} {param($s) $s -match 'natural follower reports resumed'} 20
  $null=State '\[Follower\] state=1 actor=00005986 target=00005986'
  Start-Sleep -Seconds 3
  $after=Dump
  $result.cleanupEvidence=Since $n
  if($after -notmatch 'suppressed=00005986' -or $after -notmatch 'no live session' -or $result.cleanupEvidence -match '\[Companion 00005986\] bound'){
   throw 'Native-conflict cleanup lost suppression while the same follower roster was unavailable.'
  }
  Record 'Native conflict stays suppressed when cleanup finishes before roster recovery.'
  Command 'cgf "SuitProtocolFollowerTest.DismissSarah"'
  $null=State '\[Follower\] state=0 actor=00000000 target=00000000'
  Command 'cgf "SuitProtocolFollowerTest.FollowSarah"'
  Idle 0
  Record 'A confirmed selection change permits enrollment again.'
 } elseif($Check -eq 'PendingSave'){
  $source=(Get-GameState).cellFormId
  $result.before=Sample
  AssertCabin $result.before $source
  Idle 0
  Command '00005986.moveto 002B3BC7'
  $null=State '\[Companion 00005986\].*loaded=false'
  Command 'cgf "SuitProtocolFollowerTest.DismissSarah"'
  $null=State '\[Companion 00005986\].*loaded=false .*releasing=true'
  $save=SavePrivate
  $n=@(Get-Content $log).Count
  Command ('load '+$save)
  $null=Wait-Observed 'automatic ownership restored' {Since $n} {param($s) $s -match 'restored automatic follower session'} 40
  Cell $source
  $null=State '\[Companion 00005986\].*loaded=false .*releasing=true'
  Command 'cgf "SuitProtocolFollowerTest.FollowAndreja"'
  $null=State '\[Follower\] state=1 actor=000059A9 target=000059A9'
  if((Since $n) -match '\[Companion 000059A9\] bound'){throw 'Replacement enrolled before saved cleanup completed.'}
  Command '00005986.moveto player 1.5 2 0'
  $null=State '\[Companion 000059A9\] phase=0 desired=0 scene=0 .*releasing=false automatic=true'
  $events=Since $n
  $released=$events.IndexOf('[Companion 00005986] released;')
  if($released -lt 0 -or $events.IndexOf('[Companion 000059A9] bound') -le $released){throw 'Saved companion cleanup did not precede replacement.'}
  $result.cleanupEvidence=$events
  Record 'Ship save/load retains unloaded cleanup until the old actor returns; replacement waits.'
 } else {
  $source=(Get-GameState).cellFormId
  $result.before=Sample
  AssertCabin $result.before $source
  if($result.before -notmatch 'landed=true docked=false'){throw 'Delayed cockpit checks require a landed ship.'}
  Idle 0
  $p=@(Get-Content $pap).Count
  Command ('cgf "SuitProtocolCockpitTest.Sit" '+$papyrusSeat)
  $null=Wait-Observed 'pilot chair seated' {@(Get-Content $pap|Select-Object -Skip $p)-join "`n"} {param($s) $s -match 'furniture=\[pilotseatfurniturescript'} 20
  $seconds=switch($Check){'DelayedArrival'{2.5};'PendingArrivalSave'{20.0};default{8.0}}
  $n=@(Get-Content $log).Count
  Command ('cgf "SuitProtocolCockpitTest.DelayFollowerReports" '+$seconds.ToString('0.0',[Globalization.CultureInfo]::InvariantCulture))
  $null=State '\[Follower\] state=3 actor=00000000 target=00000000'
  $travelTimer=[Diagnostics.Stopwatch]::StartNew()
  Command 'cgf "SuitProtocolCockpitTest.Dispatch" 1'
  $null=Wait-Observed 'accepted real cockpit departure' {Since $n} {param($s) $s -match '\[Cockpit\] Exit Ship accepted=true'} 15
  $null=Wait-Observed 'real exterior arrival' {Get-GameState} {param($s) $s.loaded -and !$s.snapshotStale -and $s.cellFormId -ne $source -and $s.menus.Count -eq 0} 40
  $arrival=(Get-GameState).cellFormId
  $save=$null
  if($Check -eq 'PendingArrivalSave'){
   $beforeSave=Dump
   if($beforeSave -notmatch '\[Follower\] state=3' -or $beforeSave -notmatch '\[Companion 00005986\].*releasing=false automatic=true'){
    throw 'The save did not begin with an owned companion still waiting on the roster.'
   }
   $save=SavePrivate
   $result.saveCompletedAfterDispatchSeconds=$travelTimer.Elapsed.TotalSeconds
   if($result.saveCompletedAfterDispatchSeconds -ge 5 -or (Since $n) -match 'natural follower reports resumed|\[Cockpit\] companion .*sealed on exposed arrival'){
    throw 'The save missed the original pending-arrival window; this is not pending-arrival evidence.'
   }
   Record 'Saved during real cockpit arrival while the original companion window was still pending.'
  } else {Idle 2}
  $events=Since $n
  $result.arrivalEvidence=$events
  if($events -notmatch '\[CompanionTest\] cockpit followerState=3'){throw 'The cockpit event did not see an unavailable roster.'}
  if($Check -ne 'PendingArrivalSave'){
  $accepted=[regex]::Match($events,'(?m)^\[(\d\d:\d\d:\d\d\.\d\d\d)\].*\[Cockpit\] Exit Ship accepted=true .*delayMs=([0-9.]+)')
  $resumed=[regex]::Match($events,'(?m)^\[(\d\d:\d\d:\d\d\.\d\d\d)\].*natural follower reports resumed')
  if(!$accepted.Success -or !$resumed.Success){throw 'Missing timestamps for the departure and real roster recovery.'}
  $gap=([TimeSpan]::Parse($resumed.Groups[1].Value)-[TimeSpan]::Parse($accepted.Groups[1].Value)).TotalSeconds
  if($gap -lt 0){$gap+=86400}
  # The deadline starts at the event callback, before the accepting frame.
  $gap+=[double]::Parse($accepted.Groups[2].Value,[Globalization.CultureInfo]::InvariantCulture)/1000
  $result.rosterRecoveryAfterExitSeconds=$gap
  $instant=$events -match '\[Cockpit\] companion 00005986 sealed on exposed arrival'
  if($Check -eq 'DelayedArrival'){
   if($gap -ge 5 -or !$instant -or $events -match 'OSF scene .*stowed_to_head.*actor=00005986'){throw 'Fresh roster recovery inside the arrival window did not seal instantly.'}
   Record 'Unavailable roster at Exit Ship recovers within the original window and seals without a late scene.'
  } else {
   if($gap -lt 5 -or $instant){throw 'The expired-window check did not recover after expiry without an instant arrival seal.'}
   Record 'Recovery after expiry follows ordinary exposure policy without reviving cockpit intent.'
  }
  }
  if(!$save){$save=SavePrivate}
  $n=@(Get-Content $log).Count
  Command ('load '+$save)
  $null=Wait-Observed 'arrival ownership restored' {Since $n} {param($s) $s -match 'restored automatic follower session'} 40
  Cell $arrival
  Idle 2
  Start-Sleep -Seconds 3
  Idle 2
  if((Since $n) -match '\[Cockpit\] companion .*sealed on exposed arrival'){throw 'Reload revived a transient cockpit arrival window.'}
  Record 'Exposed arrival reload restores sealed ownership without replaying cockpit intent.'
 }
 $result.outcome='passed'
} catch {$result.outcome='failed';$result.error=$_.Exception.Message;throw}
finally {
 try {
  Since $startLine | Set-Content -LiteralPath (Join-Path $script:Run.path ($attempt+'-recovery-'+$Check+'.log'))
  Write-JsonFile (Join-Path $script:Run.path ($attempt+'-recovery-'+$Check+'.json')) $result
  Add-Evidence 'companion-recovery' $result.outcome $result
 } finally {$lock.Dispose()}
}
