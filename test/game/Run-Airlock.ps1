#requires -Version 7.2
param([ValidateSet('Prepare','Cycle','OutsideChamber','CompanionBehind','CompanionWaiting')][string]$Check='Cycle',
 [switch]$Companion, [string]$BenchDirectory)
$ErrorActionPreference='Stop'
if ($BenchDirectory) {
 $null = . (Join-Path $PSScriptRoot '../../tools/Test-Companion.ps1') -Action Status -BenchDirectory $BenchDirectory
 . (Join-Path $PSScriptRoot 'Harness.ps1') -DefinitionsOnly
} else { . (Join-Path $PSScriptRoot 'Harness.ps1') }
Start-SuitCheck -Name ('airlock-' + $Check + $(if ($Companion) { '-companion' })) -SourcePath $PSCommandPath -RequireAutomatic -FreshSeconds 20 -ExpectedCell 2303994 -Details @{check=$Check;companion=[bool]$Companion;fixture='LC126MoonbaseExt04; chamber 00003DB4, inner 00003DB5, outer 00003DB2'}
function Sample {
 $p=(Get-LogMark $pap); $n=(Get-LogMark $log)
 Command 'cgf "SuitProtocolAirlockTest.Sample" 15796'
 $null=Wait-Observed 'airlock sample' {Since $p -File $pap} {param($s) $s -match '\[SuitAirlockTest\] chamber='} 8
 $b=Wait-Observed 'player and companion protocol sample' {Since $n -File $log} {param($s) $s -match '\[ProtocolDump\] availability=' -and $s -match '\[CompanionDump\] end'} 8
 (Since $p -File $pap)+"`n"+$b
}

try {
 $result.candidate = Read-JsonFile (Join-Path $script:Run.path 'payload.json')
 if($Check -eq 'Prepare') {
  $null=Invoke-ConsoleCommand 'setini "bAlwaysActive:General" 1'
  $null=Invoke-ConsoleCommand 'coc LC126MoonbaseExt04'
  Command 'cgf "Game.ForceThirdPerson"'
  if(!$Companion){Command '00005986.disable'}
  foreach($text in @('00003DB2.unlock','00003DB5.unlock','cgf "SuitProtocolAirlockTest.Enter" 15796')) {Command $text}
  $null=Wait-Observed 'occupied moonbase chamber' {Sample} {param($s) $s -match 'occupied=true'} 15
  if($Companion){Command 'cgf "SuitProtocolAirlockTest.PlaceCompanion" true'}
  Command 'cgf "SuitProtocolAirlockTest.ActivateDoor" 15794'
  $null=Wait-Observed 'outer door opened for inbound baseline' {Sample} {param($s) $s -match 'inner=15797 state=3 outer=15794 state=1'} 20
  Command 'cgf "SuitProtocolAirlockTest.ActivateDoor" 15797'
 }
 $null=Wait-Observed 'breathable inner-open baseline' {Sample} {param($s) $s -match 'inner=15797 state=1 outer=15794 state=3' -and $s -match 'phase=UNSEALED stable=UNSEALED desired=UNSEALED' -and $s -match '\[AirlockDump\].*safeInside=true'} 40
 if($Companion){
  $null=Wait-Observed 'companion unsealed baseline' {Sample} {param($s) $s -match '\[Companion 00005986\] phase=0 desired=0 scene=0 .*automatic=true'} 30
 }
 if($Check -eq 'Prepare') {
  Record 'Real vanilla inward cycle gives breathable classification and unseals on Luna.'
  $result.outcome='passed'
  return
 }
 $n=(Get-LogMark $log)
 Command 'player.setangle z 135'
 if($Companion -and $Check -eq 'Cycle') {
  # Follower movement can carry Sarah out between the setup run and the
  # measured activation. Prove real trigger occupancy at the action edge.
  Command 'cgf "SuitProtocolAirlockTest.PlaceCompanion" true'
  $null=Wait-Observed 'both actors in chamber before activation' {Sample} {param($s)
   $s -match '\[SuitAirlockTest\] chamber=15796 occupied=true' -and
   $s -match '\[SuitAirlockCompanion\] occupied=true'
  } 10
 }
 if($Check -eq 'CompanionBehind') {
  Command 'cgf "SuitProtocolAirlockTest.PlaceCompanion" false'
  $null=Wait-Observed 'companion behind inside room' {Sample} {param($s) $s -match '\[SuitAirlockCompanion\] occupied=false insideKeyword=true'} 12
 }
 if($Check -eq 'CompanionWaiting') {
  Command 'cgf "SuitProtocolFollowerTest.WaitSarah"'
  $null=Wait-Observed 'waiting companion released' {Since $n -File $log} {param($s) $s -match '\[Companion 00005986\] released; vanilla presentation restored'} 15
  $n=(Get-LogMark $log)
 }
 if($Check -eq 'OutsideChamber') {
  Command 'player.setpos y -793'
  $null=Wait-Observed 'outside trigger on inside side' {Sample} {param($s)
   $s -match '\[SuitAirlockTest\] chamber=15796 occupied=false' -and
   $s -match '\[SuitAirlockTest\] cell=[^\r\n]*insideKeyword=true'
  } 12
 }
 Command 'cgf "SuitProtocolAirlockTest.ActivateDoor" 15794'
 if($Check -eq 'OutsideChamber') {
  $null=Wait-Observed 'outer door open without occupying chamber' {Sample} {param($s) $s -match 'inner=15797 state=3 outer=15794 state=1'} 20
  $s=Sample
  if((Since $n -File $log) -match '\[Airlock\] outward cycle started' -or $s -notmatch 'phase=UNSEALED stable=UNSEALED desired=UNSEALED') {throw 'Outside-chamber activation incorrectly sealed.'}
  Record 'Nearby activation from outside the chamber did not anticipate or seal.'
  # Vanilla assigns the inside-airlock keyword during the inward cycle.
  # Re-enter before it runs so subsequent cases start with a breathable player.
  Command 'cgf "SuitProtocolAirlockTest.Enter" 15796'
  $null=Wait-Observed 'player back in chamber before inward cycle' {Sample} {param($s) $s -match '\[SuitAirlockTest\] chamber=15796 occupied=true'} 10
 } else {
  $null=Wait-Observed 'outward anticipation accepted' {Since $n -File $log} {param($s)
   $s -match '\[Airlock\] outward cycle started chamber=00003DB4 outer=00003DB2' -and
   $s -match '\[Automatic\] action -> SEALED \(breathable=true airlock=true'
  } 12
  Record 'Outward activation while occupied starts anticipated sealing without a facing check.'
  $null=Wait-Observed 'outer-open sealed hold' {Sample} {param($s) $s -match 'inner=15797 state=3 outer=15794 state=1' -and $s -match 'phase=SEALED stable=SEALED desired=SEALED' -and $s -match '\[AirlockDump\].*active=true'} 25
  Record 'Sealing completes and the active cycle holds while the outer door is open.'
  if($Companion -and $Check -eq 'Cycle') {
   $null=Wait-Observed 'companion sealed in chamber' {Sample} {param($s) $s -match '\[Companion 00005986\] phase=2 desired=1 scene=0 .*automatic=true' -and $s -match '\[SuitAirlockCompanion\] occupied=true' -and $s -match '\[AirlockDump\].*companions=[1-9]'} 20
   $events=Since $n -File $log
   if($events -notmatch '\[Companion 00005986\] automatic -> SEALED'){throw 'Companion did not seal during the cycle.'}
   $gap=Get-SceneStartGap $events 'stowed_to_head' -Minimum 0.80 -Maximum ([double]::PositiveInfinity)
   $result.sealStaggerSeconds=$gap
   Record ('Companion in the same chamber seals in its own scene, '+$gap+' seconds after player.')
  } elseif($Check -eq 'CompanionBehind') {
   $s=Sample
   if((Since $n -File $log) -match '\[Companion 00005986\] automatic -> SEALED' -or $s -notmatch '\[Companion 00005986\] phase=0 desired=0 scene=0'){throw 'Companion still inside room was incorrectly sealed.'}
   Record 'Companion behind the chamber stays unsealed while player cycles outward.'
  } elseif($Check -eq 'CompanionWaiting') {
   if((Since $n -File $log) -match '\[Companion 00005986\] automatic -> SEALED|\[Runtime\] OSF scene .*actor=00005986'){throw 'Waiting companion received an owned animation.'}
   Record 'Waiting companion is released and receives no owned cycle animation.'
  }
 }
 Command 'cgf "SuitProtocolAirlockTest.ActivateDoor" 15797'
 $null=Wait-Observed 'confirmed breathable return and normal removal' {Sample} {param($s) $s -match 'inner=15797 state=1 outer=15794 state=3' -and $s -match 'phase=UNSEALED stable=UNSEALED desired=UNSEALED' -and $s -match '\[AirlockDump\].*active=false .*safeInside=true'} 35
 Record 'Confirmed breathable return releases the cycle and returns to unsealed.'
 if($Companion -and $Check -eq 'Cycle') {
  $null=Wait-Observed 'companion removes after return' {Sample} {param($s) $s -match '\[Companion 00005986\] phase=0 desired=0 scene=0 .*automatic=true'} 25
  Record 'Companion returns to unsealed independently after the inward cycle.'
 }
 if($Check -eq 'CompanionBehind'){Command 'cgf "SuitProtocolAirlockTest.PlaceCompanion" true'}
 if($Check -eq 'CompanionWaiting'){Command 'cgf "SuitProtocolFollowerTest.ResumeSarah"'}
 $result.outcome='passed'
} catch { Set-SuitCheckFailure $_; throw } finally {
    Complete-SuitCheck
}
