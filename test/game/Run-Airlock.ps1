#requires -Version 7.2
param([ValidateSet('Prepare','Cycle','OutsideChamber','CompanionBehind','CompanionWaiting')][string]$Check='Cycle', [switch]$Companion)
$ErrorActionPreference='Stop'
$repo=[IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../..'))
$null=. (Join-Path $repo 'tools/Test-Companion.ps1') -Action Status
$lock=[IO.File]::Open((Join-Path $script:HarnessRoot 'state/runner.lock'),'OpenOrCreate','ReadWrite','None')
$log=Join-Path $script:Run.logs 'Suit Protocol.log'
$pap=Join-Path $script:GameDocuments 'Logs/Script/Papyrus.0.log'
$attempt=Get-Date -Format 'HHmmss'
$result=@{outcome='running';check=$Check;companion=[bool]$Companion;checks=@();fixture='LC126MoonbaseExt04; chamber 00003DB4, inner 00003DB5, outer 00003DB2'}
function Since([string]$file,[int]$n) {@(Get-Content $file|Select-Object -Skip $n)-join "`n"}
function Command([string]$text) {
 $null=Wait-Observed 'fresh background airlock fixture' {Get-GameState} {param($s) $s.loaded -and !$s.snapshotStale -and $s.menus.Count -eq 0 -and $s.cellFormId -eq 2303994} 20
 $null=Invoke-ConsoleCommand $text
}
function Sample {
 $p=@(Get-Content $pap).Count; $n=@(Get-Content $log).Count
 Command 'cgf "SuitProtocolAirlockTest.Sample" 15796'
 $a=Wait-Observed 'airlock sample' {Since $pap $p} {param($s) $s -match '\[SuitAirlockTest\] chamber='} 8
 $b=Wait-Observed 'player and companion protocol sample' {Since $log $n} {param($s) $s -match '\[EnvironmentProbe\] safeAirlockInterior=' -and $s -match '\[Follower\] state='} 8
 $a+"`n"+$b
}
function Record([string]$message) {$result.checks+=$message; Write-Host ('PASS: '+$message)}
try {
 if($Check -eq 'Prepare') {
  $null=Invoke-ConsoleCommand 'setini "bAlwaysActive:General" 1'
  $null=Invoke-ConsoleCommand 'coc LC126MoonbaseExt04'
  if(!$Companion){Command '00005986.disable'}
  foreach($text in @('00003DB2.unlock','00003DB5.unlock','cgf "SuitProtocolAirlockTest.Enter" 15796')) {Command $text}
  $null=Wait-Observed 'occupied moonbase chamber' {Sample} {param($s) $s -match 'occupied=true'} 15
  if($Companion){Command 'cgf "SuitProtocolAirlockTest.PlaceCompanion" true'}
  Command 'cgf "SuitProtocolAirlockTest.ActivateDoor" 15794'
  $null=Wait-Observed 'outer door opened for inbound baseline' {Sample} {param($s) $s -match 'inner=15797 state=3 outer=15794 state=1'} 20
  Command 'cgf "SuitProtocolAirlockTest.ActivateDoor" 15797'
 }
 $null=Wait-Observed 'breathable inner-open baseline' {Sample} {param($s) $s -match 'inner=15797 state=1 outer=15794 state=3' -and $s -match 'phase=UNSEALED stable=UNSEALED desired=UNSEALED' -and $s -match 'source=AIRLOCK_INTERIOR'} 40
 if($Companion){
  $null=Wait-Observed 'companion unsealed baseline' {Sample} {param($s) $s -match '\[Companion 00005986\] phase=0 desired=0 scene=0 .*automatic=true'} 30
 }
 if($Check -eq 'Prepare') {
  Record 'Real vanilla inward cycle gives breathable classification and unseals on Luna.'
  $result.outcome='passed'
  return
 }
 $n=@(Get-Content $log).Count
 Command 'player.setangle z 135'
 if($Check -eq 'CompanionBehind') {
  Command 'cgf "SuitProtocolAirlockTest.PlaceCompanion" false'
  $null=Wait-Observed 'companion behind inside room' {Sample} {param($s) $s -match '\[SuitAirlockCompanion\] occupied=false insideKeyword=true'} 12
 }
 if($Check -eq 'CompanionWaiting') {
  Command 'cgf "SuitProtocolFollowerTest.WaitSarah"'
  $null=Wait-Observed 'waiting companion released' {Since $log $n} {param($s) $s -match '\[Companion 00005986\] released; vanilla presentation restored'} 15
  $n=@(Get-Content $log).Count
 }
 if($Check -eq 'OutsideChamber') {
  Command 'player.setpos y -793'
  $null=Wait-Observed 'outside trigger on inside side' {Sample} {param($s) $s -match 'occupied=false' -and $s -match 'insideKeyword=true'} 12
 }
 Command 'cgf "SuitProtocolAirlockTest.ActivateDoor" 15794'
 if($Check -eq 'OutsideChamber') {
  $null=Wait-Observed 'outer door open without occupying chamber' {Sample} {param($s) $s -match 'inner=15797 state=3 outer=15794 state=1'} 20
  $s=Sample
  if((Since $log $n) -match '\[Airlock\] active=true' -or $s -notmatch 'phase=UNSEALED stable=UNSEALED desired=UNSEALED') {throw 'Outside-chamber activation incorrectly sealed.'}
  Record 'Nearby activation from outside the chamber did not anticipate or seal.'
 } else {
  $null=Wait-Observed 'outward anticipation accepted' {Since $log $n} {param($s) $s -match '\[Airlock\] active=true' -and $s -match '\[Departure\] player anticipation started'} 8
  Record 'Outward activation while occupied starts anticipated sealing without a facing check.'
  $null=Wait-Observed 'outer-open sealed hold' {Sample} {param($s) $s -match 'inner=15797 state=3 outer=15794 state=1' -and $s -match 'phase=SEALED stable=SEALED desired=SEALED' -and $s -match '\[AirlockDump\].*active=true'} 25
  Record 'Sealing completes and the active cycle holds while the outer door is open.'
  if($Companion -and $Check -eq 'Cycle') {
   $null=Wait-Observed 'companion sealed in chamber' {Sample} {param($s) $s -match '\[Companion 00005986\] phase=2 desired=1 scene=0 .*automatic=true' -and $s -match '\[AirlockDump\].*companion=00005986'} 20
   $events=Since $log $n
   if($events -notmatch '\[Departure\] companion 00005986 anticipation started'){throw 'Companion did not anticipate the cycle.'}
   $starts=[regex]::Matches($events,'\[(\d\d:\d\d:\d\d\.\d{3})\].*\[Runtime\] OSF scene ''suitprotocol.route.helmet.stowed_to_head[^\r\n]+actor=(00000014|00005986)')
   $p=$starts|Where-Object {$_.Groups[2].Value -eq '00000014'}|Select-Object -First 1
   $c=$starts|Where-Object {$_.Groups[2].Value -eq '00005986'}|Select-Object -First 1
   if(!$p -or !$c){throw 'Missing independent player/companion sealing scenes.'}
   $gap=([TimeSpan]::Parse($c.Groups[1].Value)-[TimeSpan]::Parse($p.Groups[1].Value)).TotalSeconds
   if($gap -lt 1.95){throw ('Companion stagger too short: '+$gap)}
   $result.sealStaggerSeconds=$gap
   Record ('Companion in the same chamber seals in its own scene, '+$gap+' seconds after player.')
  } elseif($Check -eq 'CompanionBehind') {
   $s=Sample
   if((Since $log $n) -match '\[Departure\] companion 00005986 anticipation started' -or $s -notmatch '\[Companion 00005986\] phase=0 desired=0 scene=0'){throw 'Companion still inside room was incorrectly sealed.'}
   Record 'Companion behind the chamber stays unsealed while player cycles outward.'
  } elseif($Check -eq 'CompanionWaiting') {
   if((Since $log $n) -match '\[Departure\] companion 00005986 anticipation started|\[Runtime\] OSF scene .*actor=00005986'){throw 'Waiting companion received an owned animation.'}
   Record 'Waiting companion is released and receives no owned cycle animation.'
  }
 }
 Command 'cgf "SuitProtocolAirlockTest.ActivateDoor" 15797'
 $null=Wait-Observed 'confirmed breathable return and normal removal' {Sample} {param($s) $s -match 'inner=15797 state=1 outer=15794 state=3' -and $s -match 'phase=UNSEALED stable=UNSEALED desired=UNSEALED' -and $s -match '\[AirlockDump\].*active=false' -and $s -match 'source=AIRLOCK_INTERIOR'} 35
 Record 'Confirmed breathable return releases the cycle and returns to unsealed.'
 if($Companion -and $Check -eq 'Cycle') {
  $null=Wait-Observed 'companion removes after return' {Sample} {param($s) $s -match '\[Companion 00005986\] phase=0 desired=0 scene=0 .*automatic=true'} 25
  Record 'Companion returns to unsealed independently after the inward cycle.'
 }
 if($Check -eq 'CompanionBehind'){Command 'cgf "SuitProtocolAirlockTest.PlaceCompanion" true'}
 if($Check -eq 'CompanionWaiting'){Command 'cgf "SuitProtocolFollowerTest.ResumeSarah"'}
 if($Check -eq 'OutsideChamber') {Command 'cgf "SuitProtocolAirlockTest.Enter" 15796'}
 $result.outcome='passed'
} catch {$result.outcome='failed';$result.error=$_.Exception.Message;throw}
finally {
 $suffix=if($Companion){'-companion'}else{''}
 Write-JsonFile (Join-Path $script:Run.path ($attempt+'-airlock-'+$Check+$suffix+'.json')) $result
 Add-Evidence 'airlock' $Check $result
 $lock.Dispose()
}
