#requires -Version 7.2
param(
 [Parameter(Mandatory)][ValidateRange(1,4294967295)][uint32]$Door,
 [ValidateSet('Breathable','Docked')][string]$Check='Breathable',
 [Parameter(Mandatory)][ValidateRange(1,4294967295)][uint32]$ExpectedCell,
 [switch]$Reload
)
$ErrorActionPreference='Stop'
. (Join-Path $PSScriptRoot 'Harness.ps1')
$papyrusDoor=(ConvertTo-PapyrusInt $Door)
Start-SuitCheck -Name ('safe-ship-hatch-' + $Check) -FreshSeconds 30 -Details @{door=$Door;check=$Check;reload=[bool]$Reload} -SourcePath $PSCommandPath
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
 $reference='\[SuitDoorTest\] ref=\[[^\r\n]*?\('+$door+'\)>\] cell=\[Cell <[^\r\n]*?\('+$source+'\)>\] target=\[Cell <[^\r\n]*?\('+$destination+'\)>\] locked=false inaccessible=false disabled=false'
 if($inspection -notmatch $reference){throw 'The inspected hatch must be accessible in the source cell and lead to the expected destination.'}
}
function Assert-NoSealing([string]$events) {
 if($events -match 'anticipation started|OSF scene .*stowed_to_head.*actor=(00000014|00005986)|\[Cockpit\].*sealed'){throw 'Safe hatch travel triggered sealing.'}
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
 $events=Since $line -File $log
 $result[$label+'Reload']=@{save=$save;cell=('{0:X8}' -f $cell);sample=$s;evidence=$events}
 Assert-NoSealing $events
 Record ($Check+' '+$label+' reload restores both actors unsealed.')
}
try {
 $result.before=Sample
 $source=(Get-GameState).cellFormId
 $sourceHex='{0:X8}' -f $source
 Assert-ShipFixture $result.before $sourceHex $Check
 $p=(Get-LogMark $pap)
 Command ('cgf "SuitProtocolDoorTest.Inspect" '+$papyrusDoor)
 $result.doorEvidence=Wait-Observed 'door inspection' {Since $p -File $pap} {param($s) $s -match 'door xyz='} 8
 Assert-HatchDestination $result.doorEvidence ('{0:X8}' -f $Door) $sourceHex ('{0:X8}' -f $ExpectedCell)
 Unsealed
 $n=(Get-LogMark $log)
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
