#requires -Version 7.2
# Inject event orderings into the live service; actual LOS polling and OSF scenes
# still run. These checks do not establish how often the faults happen naturally.
$ErrorActionPreference='Stop'
$repo=[IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../..'))
$null=. (Join-Path $repo 'tools/Test-Companion.ps1') -Action Status
if(!$script:Run.cockpitCandidate){throw 'Requires the private guarded candidate.'}
$lease=[IO.File]::Open((Join-Path $script:HarnessRoot 'state/runner.lock'),'OpenOrCreate','ReadWrite','None')
$log=Join-Path $script:Run.logs 'Suit Protocol.log'
$pap=Join-Path $script:GameDocuments 'Logs/Script/Papyrus.0.log'
$attempt=Get-Date -Format 'HHmmss'
$start=@(Get-Content $log).Count
$result=@{outcome='running';checks=@();stimulus='Bounded event-order fault injection on real approach reports and OSF scenes';sourceRevision=(git -C $repo rev-parse HEAD)}
function Since([int]$n){@(Get-Content $log|Select-Object -Skip $n)-join "`n"}
function Command([string]$s){$null=Invoke-ConsoleCommand $s}
function Cell([uint32]$id){$null=Wait-Observed 'fresh expected cell' {Get-GameState} {param($s) $s.loaded -and !$s.snapshotStale -and $s.cellFormId -eq $id -and $s.menus.Count -eq 0} 40}
function Dump {
 $n=@(Get-Content $log).Count
 Command 'cgf "SuitProtocolNative.DebugDumpProtocol"'
 Wait-Observed 'complete player dump' {Since $n} {param($s) $s -match '\[EnvironmentProbe\] ship inSpace='} 8
}
function Stable([string]$phase){Wait-Observed ('stable '+$phase) {Dump} {param($s) $s -match ('state phase='+$phase+' stable='+$phase+' desired='+$phase+' visual='+$phase+'.*active=false')} 35}
function Record([string]$s){$result.checks+=$s;Write-Host ('PASS: '+$s)}
function ResetApproach {
 Command 'cgf "SuitProtocolCockpitTest.DepartureRace" 0'
 $p=@(Get-Content $pap).Count
 Command 'cgf "SuitProtocolDepartureTest.Point" -34.3883 -22.7065 -20.9895 "race-reset"'
 $null=Wait-Observed 'fixture position' {@(Get-Content $pap|Select-Object -Skip $p)-join "`n"} {param($s) $s -match 'label=race-reset '} 10
 Start-Sleep -Milliseconds 1200
 Command 'cgf "SuitProtocolNative.ForceReconciliation"'
 $null=Stable 'UNSEALED'
}
function Approach([int]$action) {
 $n=@(Get-Content $log).Count
 Command ('cgf "SuitProtocolCockpitTest.DepartureRace" '+$action)
 $null=Wait-Observed 'race control armed' {Since $n} {param($s) $s -match ('\[DepartureRaceTest\] armed action='+$action)} 8
 Command 'player.setangle z 135'
 Command 'cgf "SuitProtocolCockpitTest.Path" -34.3883 -22.7065 -36.5096 -20.5852 -20.9895 3.5'
 $n
}
try {
 Copy-Item -LiteralPath $PSCommandPath -Destination (Join-Path $script:Run.path ($attempt+'-Run-DepartureRaces.ps1'))
 $result.session=Get-GameState
 Command 'coc CityCydoniaMainLevel'
 Cell 0x2B3DA2
 Command '00005986.disable'
 Command 'cgf "Game.ForceThirdPerson"'
 ResetApproach
 $before=Dump
 $baseFallback=[int]([regex]::Match($before,'fallbacks=(\d+)').Groups[1].Value)
 $n=Approach 2
 $events=Wait-Observed 'failure injected into the withdrawn scene callback' {Since $n} {param($s) $s -match '\[DepartureRaceTest\] real scene end handle=\d+ providerResult=\d+ injectedFailure=true'} 20
 if($events -notmatch 'withdraw then stop uncommitted scene=\d+ visual=false'){throw 'Failure did not occur before helmet commit.'}
 if($events -notmatch 'external stop accepted=true'){throw 'The external OSF cancellation was not accepted.'}
 $after=Stable 'UNSEALED'
 Start-Sleep -Seconds 6
 $after=Stable 'UNSEALED'
 if($after -notmatch '\[DepartureDump\].*active=false' -or [int]([regex]::Match($after,'fallbacks=(\d+)').Groups[1].Value) -ne $baseFallback){throw 'Withdrawn failed scene used an instant seal or retained intent.'}
 if([regex]::Matches((Since $n),'OSF scene .*stowed_to_head.*actor=00000014').Count -ne 1){throw 'Withdrawn failure started another sealing scene.'}
 $result.withdrawnFailure=Since $n
 $null=Save-Capture ($attempt+'-withdrawn-failure-unsealed')
 Record 'Withdrawing an uncommitted seal before a failure-injected OSF callback restores unsealed state without fallback or replay.'

 ResetApproach
 $n=Approach 3
 $events=Wait-Observed 'denied pre-activation reply withdraws intent' {Since $n} {param($s) $s -match 'denied refresh action=3' -and $s -match 'after denied refresh active=false destination=00000000'} 20
 $result.beforeActivation=$events
 $null=Wait-Observed 'fixture path completes' {Since $n} {param($s) $s -match '\[ApproachTest\] done'} 10
 Record 'The same denied refresh before activation withdraws departure intent.'

 ResetApproach
 $n=Approach 1
 $events=Wait-Observed 'activation retires denied refresh' {Since $n} {param($s) $s -match 'denied refresh action=1' -and $s -match 'after denied refresh active=true destination=(?!00000000)[0-9A-F]{8}'} 20
 $null=Stable 'SEALED'
 Start-Sleep -Seconds 4
 $after=Dump
 if($after -notmatch '\[DepartureDump\].*active=true' -or $after -notmatch 'state phase=SEALED stable=SEALED desired=SEALED visual=SEALED'){throw 'Committed hold did not survive beyond normal clearance freshness.'}
 $result.afterActivation=Since $n
 Record 'A denied refresh delivered after matching activation cannot revoke the committed transit hold.'
 Command '002B3BC7.activate player'
 Cell 0x2C7792
 $null=Stable 'SEALED'
 Record 'Actual exit after the injected race retains the sealed helmet outside.'
 Command '002DC7E0.activate player'
 Cell 0x2B3DA2
 $null=Stable 'UNSEALED'
 Record 'Returning inside after the committed hold restores ordinary removal.'
 $fixture=Read-JsonFile (Join-Path $script:FixtureRoot 'fixture.json')
 foreach($f in $fixture.files){if((Get-FileHash (Join-Path (Split-Path $fixture.sourceSave -Parent) $f.name)).Hash -ne $f.sha256){throw 'Original save changed.'}}
 $result.originalSaveAndSidecarsUnchanged=$true
 $result.outcome='passed'
} catch {$result.outcome='failed';$result.error=$_.Exception.Message;throw}
finally {
 try {
 Since $start|Set-Content (Join-Path $script:Run.path ($attempt+'-departure-races.log'))
 Write-JsonFile (Join-Path $script:Run.path ($attempt+'-departure-races.json')) $result
 Add-Evidence 'departure-races' $result.outcome $result
 } finally {$lease.Dispose()}
}
