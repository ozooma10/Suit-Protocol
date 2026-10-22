#requires -Version 7.2
param([Parameter(Mandatory)][uint32]$Seat, [ValidateSet('Breathable','Docked')][string]$Check='Breathable',
 [ValidateRange(1,4294967295)][uint32]$ExpectedDockedCell=0x1285B)
$ErrorActionPreference='Stop'
$papyrusSeat=[BitConverter]::ToInt32([BitConverter]::GetBytes($Seat),0)
$repo=[IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../..'))
$null=. (Join-Path $repo 'tools/Test-Companion.ps1') -Action Status
$lock=[IO.File]::Open((Join-Path $script:HarnessRoot 'state/runner.lock'),'OpenOrCreate','ReadWrite','None')
$log=Join-Path $script:Run.logs 'Suit Protocol.log'
$pap=Join-Path $script:GameDocuments 'Logs/Script/Papyrus.0.log'
$attempt=Get-Date -Format 'HHmmss'
$result=@{outcome='running';seat=$Seat;check=$Check;expectedDockedCell=$ExpectedDockedCell;checks=@()}
function Since([string]$file,[int]$n) {@(Get-Content $file|Select-Object -Skip $n)-join "`n"}
function Command([string]$s) {
 $null=Wait-Observed 'fresh background ship fixture' {Get-GameState} {param($v) $v.loaded -and !$v.snapshotStale} 30
 $null=Invoke-ConsoleCommand $s
}
function Dump {
 $n=@(Get-Content $log).Count
 Command 'cgf "SuitProtocolNative.DebugDumpProtocol"'
 Command 'cgf "SuitProtocolNative.DebugDumpCompanion"'
 Wait-Observed 'ship protocol dump' {Since $log $n} {param($s) $s -match '\[EnvironmentProbe\] safeAirlockInterior=' -and $s -match '\[Follower\] state='} 8
}
function Unsealed {
 Wait-Observed 'player and following companion unsealed' {Dump} {param($s)
  $s -match 'state phase=UNSEALED stable=UNSEALED desired=UNSEALED.*active=false' -and
  $s -match '\[Companion 00005986\] phase=0 desired=0 scene=0 .*automatic=true'
 } 40
}
function Sample {
 $n=@(Get-Content $pap).Count
 Command 'cgf "SuitProtocolShipTest.Sample"'
 Wait-Observed 'ship and companion sample' {Since $pap $n} {param($s) $s -match '\[SuitShipCompanion\] cell='} 8
}
function Record([string]$s) {$result.checks+=$s;Write-Host ('PASS: '+$s)}
try {
 Copy-Item -LiteralPath $PSCommandPath -Destination (Join-Path $script:Run.path ($attempt+'-Run-CockpitSafeExit.ps1'))
 $source=(Get-GameState).cellFormId
 $s=Sample
 $result.before=$s
 $homeShipPattern='currentShip=\[SpaceshipReference <[^\r\n]*?\((?<ship>[0-9A-F]{8})\)>\] home=\[SpaceshipReference <[^\r\n]*?\(\k<ship>\)>\]'
 if($s -notmatch $homeShipPattern){throw 'Start inside the current home ship.'}
 if($Check -eq 'Breathable' -and $s -notmatch 'landed=true docked=false'){throw 'Expected a genuinely landed ship.'}
 if($Check -eq 'Docked' -and $s -notmatch 'landed=false docked=true'){throw 'Expected a genuinely docked ship, not a landed fixture.'}
 $null=Unsealed
 $n=@(Get-Content $pap).Count
 Command ('cgf "SuitProtocolCockpitTest.Sit" '+$papyrusSeat)
 $null=Wait-Observed 'seated in pilot chair' {Since $pap $n} {param($s) $s -match 'furniture=\[pilotseatfurniturescript'} 20
 $n=@(Get-Content $log).Count
 Command 'cgf "SuitProtocolCockpitTest.Dispatch" 0'
 $probe=Wait-Observed 'native cockpit destination sample' {Since $log $n} {param($s) $s -match '\[CockpitTest\] marker='} 8
 $result.destinationProbe=$probe
 if($Check -eq 'Breathable' -and $probe -notmatch 'destination=(?!00000000)[0-9A-F]+ environment=BREATHABLE'){throw 'Breathable destination was not positively classified.'}
 if($Check -eq 'Docked' -and $probe -notmatch 'marker=00000000 destination=00000000 environment=UNKNOWN'){throw 'Docked destination incorrectly used a landed marker.'}
 $null=Unsealed
 Record ($Check+' seated idle stays unsealed for player and companion.')
 $null=Save-Capture ($attempt+'-'+$Check+'-cockpit')
 $n=@(Get-Content $log).Count
 Command 'cgf "SuitProtocolCockpitTest.Dispatch" 1'
 $null=Wait-Observed 'Exit Ship event handled without exposure anticipation' {Since $log $n} {param($s) $s -match '\[Cockpit\] Exit Ship accepted=false current=true'} 15
 $null=Wait-Observed 'real destination arrival' {Get-GameState} {param($s) $s.loaded -and !$s.snapshotStale -and $s.cellFormId -ne $source} 30
 if($Check -eq 'Docked' -and (Get-GameState).cellFormId -ne $ExpectedDockedCell){throw 'Docked Exit Ship did not arrive in the explicitly expected station cell.'}
 $null=Unsealed
 $null=Wait-Observed 'safe arrival with fade complete' {Dump} {param($s)
  # Stations have no planet atmosphere. The docked path intentionally leaves
  # destination anticipation unresolved and follows the actor's native policy.
  $safe=if($Check -eq 'Breathable'){$s -match 'environment=BREATHABLE'}else{
   $s -match ('cell='+('{0:X8}' -f $ExpectedDockedCell)+' ') -and $s -match 'interior=true exterior=false' -and
   $s -match 'policy=UNSEALED canHide=true forceHide=false' -and $s -notmatch 'environment=EXPOSED'
  }
  $safe -and $s -match 'availability=AVAILABLE blocker=NONE'
 } 20
 Start-Sleep -Seconds 3
 $null=Unsealed
 $events=Since $log $n
 $result.exitEvidence=$events
 if($events -match '\[Cockpit\] committed instant seal|\[Cockpit\] companion .*sealed|OSF scene .*stowed_to_head.*actor=(00000014|00005986)|\[Departure\] (player|companion).*anticipation started'){throw 'Safe/docked exit incorrectly triggered sealing.'}
 $result.after=Sample
 Record ($Check+' Exit Ship travels to the real breathable destination without sealing either actor.')
 $null=Save-Capture ($attempt+'-'+$Check+'-arrival')
 $result.outcome='passed'
} catch {$result.outcome='failed';$result.error=$_.Exception.Message;throw}
finally {
 Write-JsonFile (Join-Path $script:Run.path ($attempt+'-cockpit-'+$Check+'.json')) $result
 Add-Evidence 'cockpit-safe-exit' $result.outcome $result
 $lock.Dispose()
}
