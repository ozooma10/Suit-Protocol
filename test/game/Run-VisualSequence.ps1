#requires -Version 7.2
param(
 [Parameter(Mandatory)][ValidatePattern('^[a-z0-9-]+$')][string]$SequenceName,
 [switch]$Sealed,
 [switch]$ReleaseCompanion,
 [ValidateRange(0,10)][int]$CaptureDelaySeconds=0
)
$ErrorActionPreference='Stop'
$repo=[IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../..'))
$null=. (Join-Path $repo 'tools/Test-Companion.ps1') -Action Status
if(!$script:Run.motionCapture){throw 'Start with -Automatic -MotionCapture.'}
$lease=[IO.File]::Open((Join-Path $script:HarnessRoot 'state/runner.lock'),'OpenOrCreate','ReadWrite','None')
$log=Join-Path $script:Run.logs 'Suit Protocol.log'
$start=@(Get-Content $log).Count
$tag=(Get-Date -Format 'HHmmss')+'-'+$SequenceName
$result=@{outcome='running';visualReview='pending';sealed=[bool]$Sealed;releaseCompanion=[bool]$ReleaseCompanion;captureDelaySeconds=$CaptureDelaySeconds;stimulus='Explicit production requests in a private breathable fixture, normal playback speed'}
function Since([int]$n){@(Get-Content $log|Select-Object -Skip $n)-join "`n"}
function Dump {
 $n=@(Get-Content $log).Count
 $null=Invoke-ConsoleCommand 'cgf "SuitProtocolNative.DebugDumpProtocol"'
 $null=Invoke-ConsoleCommand 'cgf "SuitProtocolNative.DebugDumpCompanion"'
 Wait-Observed 'both actor dumps' {Since $n} {param($s) $s -match '\[Follower\] state=' -and $s -match '\[EnvironmentProbe\] safeAirlockInterior='} 8
}
try {
 $result.session=Get-GameState
 if(!$result.session.loaded -or $result.session.snapshotStale){throw 'Fresh loaded gameplay required.'}
 $result.before=Dump
 $opposite=if($Sealed){'UNSEALED'}else{'SEALED'}
 $phase=if($Sealed){0}else{2}
 if($result.before -notmatch ('state phase='+$opposite+' stable='+$opposite+'.*active=false') -or
    $result.before -notmatch ('\[Companion 00005986\] phase='+$phase+' .*scene=0 hold=0 loaded=true')){throw 'Both actors must start settled in the opposite state.'}
 Copy-Item -LiteralPath $PSCommandPath -Destination (Join-Path $script:Run.path ($tag+'-runner.ps1'))
 $status=Invoke-Input 'status'
 # Allow for window chrome; retain the helper's 512 MiB limit at larger sizes.
 $count=[Math]::Min(60,[Math]::Floor((490MB)/(($status.clientWidth+32)*($status.clientHeight+64)*4)))
 if($count -lt 20){throw 'Capture window is too large for a useful sequence.'}
 $interval=[int][Math]::Ceiling(11000/($count-1))
 $null=Invoke-ConsoleCommand ('cgf "SuitProtocolVisualTest.Pair" '+$Sealed.IsPresent.ToString().ToLowerInvariant()+' '+$ReleaseCompanion.IsPresent.ToString().ToLowerInvariant())
 if($CaptureDelaySeconds){Start-Sleep -Seconds $CaptureDelaySeconds}
 $result.captureStartedAt=[DateTimeOffset]::UtcNow.ToString('o')
 $capture=Invoke-Input 'capture' @('--path',(Join-Path $script:Run.path ($tag+'.png')),'--frames',[string]$count,'--interval-ms',[string]$interval,'--timeout-ms','20000')
 $result.capture=$capture
 if(!$capture.completed -or @($capture.frames).Count -ne $count){throw 'Incomplete frame sequence.'}
 foreach($frame in $capture.frames){
  $b=[IO.File]::ReadAllBytes($frame.path)
  if($b.Length -lt 32 -or [BitConverter]::ToString($b[0..7]) -ne '89-50-4E-47-0D-0A-1A-0A' -or [BitConverter]::ToString($b[($b.Length-12)..($b.Length-1)]) -ne '00-00-00-00-49-45-4E-44-AE-42-60-82'){throw 'Incomplete PNG.'}
 }
 $result.captureSpanSeconds=([long]$capture.frames[-1].frameTime100ns-[long]$capture.frames[0].frameTime100ns)/1e7
 $target=if($Sealed){'SEALED'}else{'UNSEALED'}
 $phase=if($Sealed){2}else{0}
 $result.after=Wait-Observed 'expected endpoints after captured motion' {Dump} {param($s)
  $player=$s -match ('state phase='+$target+' stable='+$target+' desired='+$target+' visual='+$target+'.*active=false')
  $companion=if($ReleaseCompanion){$s -match 'no live session; saved binding 00000000'}else{$s -match ('\[Companion 00005986\] phase='+$phase+' .*scene=0 hold=0 loaded=true')}
  $player -and $companion
 } 25
 $events=Since $start
 $route=if($Sealed){'stowed_to_head'}else{'head_to_(held|stowed)'}
 foreach($actor in @('00000014','00005986')){if($events -notmatch ('OSF scene .*'+$route+'.*actor='+$actor)){throw 'Missing actor transition.'}}
 if($ReleaseCompanion -and $events -notmatch '\[Companion 00005986\] released;'){throw 'No completed companion release.'}
 $result.endpointCapture=Save-Capture ($tag+'-endpoint')
 $result.outcome='passed-native-and-capture-pending-visual-review'
 Write-Host "Captured $count frames over $($result.captureSpanSeconds) seconds: $tag"
} catch {$result.outcome='failed';$result.error=$_.ToString();throw}
finally {
 try {
  Since $start|Set-Content (Join-Path $script:Run.path ($tag+'.log'))
  Write-JsonFile (Join-Path $script:Run.path ($tag+'.json')) $result
  Add-Evidence 'visual-sequence' $result.outcome $result
 } finally {$lease.Dispose()}
}
