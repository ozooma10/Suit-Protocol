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
if(!$TravelOnly -and $Path.Count -ne 4){throw 'Path needs start X/Y and end X/Y from an inspected layout.'}
if(!$TravelOnly -and !$PSBoundParameters.ContainsKey('Z')){throw 'Approach requires the inspected floor height.'}
. (Join-Path $PSScriptRoot 'Harness.ps1')
$papyrusDoor=(ConvertTo-PapyrusInt $Door)
Start-SuitCheck -Name ('safe-ship-hatch-' + $Check) -FreshSeconds 30 -Details @{door=$Door;path=$Path;z=$Z;check=$Check;travelOnly=[bool]$TravelOnly;reload=[bool]$Reload;nativePath=[bool]$NativePath} -SourcePath $PSCommandPath
function Dump { Get-Dump Both }
function Unsealed {
 $null=Wait-Observed 'both actors unsealed' {Dump} {param($s)
  $s -match 'state phase=UNSEALED stable=UNSEALED desired=UNSEALED.*active=false' -and
  $s -match '\[Companion 00005986\] phase=0 desired=0 scene=0 hold=0 loaded=true fitted=true reconcile=false releasing=false automatic=true'
 } 40
}
function Sample { Get-ShipSample -Companion }

function Assert-ShipFixture([string]$sample,[string]$cell,[string]$kind) {
 # The current ship must be the home ship, not the station we just visited.
 $homeShipPattern=(Get-HomeShipPattern)+' furniture=None'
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
 Save-PrivateGame $save
 $line=(Get-LogMark $log)
 Command ('load '+$save)
 $null=Wait-Observed 'follower ownership restored from ship save' {Since $line -File $log} {param($s) $s -match 'restored automatic follower session'} 40
 $null=Wait-Cell $cell -Timeout 30 -AllowMenus
 Unsealed
 $s=Sample
 if($s -notmatch ('\[SuitShipCompanion\] cell=.*\('+('{0:X8}' -f $cell)+'\)')){throw 'Reload separated the companion from the saved cell.'}
 if((Dump) -notmatch '\[DepartureDump\].*armed=false active=false'){throw 'Reload retained stale departure intent.'}
 $events=Since $line -File $log
 $result[$label+'Reload']=@{save=$save;cell=('{0:X8}' -f $cell);sample=$s;evidence=$events}
 Assert-NoSealing $events
 Record ($Check+' '+$label+' reload restores both actors unsealed and clears departure intent.')
}
try {
 $result.before=Sample
 $source=(Get-GameState).cellFormId
 $sourceHex='{0:X8}' -f $source
 Assert-ShipFixture $result.before $sourceHex $Check
 $p=(Get-LogMark $pap)
 Command ('cgf "SuitProtocolDepartureTest.Inspect" '+$papyrusDoor)
 $result.doorEvidence=Wait-Observed 'door inspection' {Since $p -File $pap} {param($s) $s -match 'door xyz='} 8
 Assert-HatchDestination $result.doorEvidence ('{0:X8}' -f $Door) $sourceHex ('{0:X8}' -f $ExpectedCell)
 Unsealed
 $n=(Get-LogMark $log)
 if(!$TravelOnly) {
 Command ('player.setpos x '+$Path[0])
 Command ('player.setpos y '+$Path[1])
 Command ('player.setpos z '+$Z)
 # Deliberately face against the sampled movement vector.
 $yaw=([Math]::Atan2($Path[2]-$Path[0],$Path[3]-$Path[1])*180/[Math]::PI+180)%360
 Command ('player.setangle z '+$yaw)
 Unsealed
 $n=(Get-LogMark $log)
 $p=(Get-LogMark $pap)
 if($NativePath){Command ('cgf "SuitProtocolCockpitTest.Path" '+($Path -join ' ')+' '+$Z+' 3.5')}
 else{Command ('cgf "SuitProtocolApproachProbe.Path" '+($Path -join ' ')+' '+$Z+' 3.5 "safe-ship-'+$Check+'" '+$papyrusDoor)}
 $result.positionSamples = if ($NativePath) {
  @(Wait-Trajectory ('safe-ship-'+$Check) $n -File $log -Native -Timeout 15 -PassThru)
 } else { @(Wait-Trajectory ('safe-ship-'+$Check) $p -Timeout 15 -PassThru) }
 $null=Wait-Observed 'clear hatch approach' {
  Get-Clearance $Door -Timeout 5
 } {param($s) $s -match '\[SuitDoorPoint\].*clear=true'} 8
 $doorHex='{0:X8}' -f $Door
 $null=Wait-Observed 'approach armed without anticipation' {Dump} {param($s) $s -match ('\[DepartureDump\] nearby='+$doorHex+'.*armed=true active=false')} 10
 $expected=if($Check -eq 'Breathable'){'BREATHABLE'}else{'UNKNOWN'}
 $report=Wait-Observed 'fresh actual hatch destination report' {Since $n -File $log} {param($s) $s -match ('\[Departure\] door='+$doorHex+' .*environment='+$expected)} 10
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
 $events=Since $n -File $log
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
} catch { Set-SuitCheckFailure $_; throw } finally {
    Complete-SuitCheck
}
