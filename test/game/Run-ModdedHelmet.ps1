#requires -Version 7.2
[CmdletBinding()]
param(
    [Parameter(Mandatory)][ValidateRange(1,16777215)][int]$LocalID,
    [Parameter(Mandatory)][string]$EditorID,
    [switch]$ExpectWorn,
    [int]$FrontAngle = 215,
    [int]$StowAngle = 35
)
. (Join-Path $PSScriptRoot 'Harness.ps1')
$plugin = $script:Run['helmetPlugin']
if (!$plugin) { throw 'Start Test-Companion with -HelmetPlugin and -CandidateData first.' }
$name = 'helmet-{0:X6}' -f $LocalID
Start-SuitCheck -Name $name -SourcePath $PSCommandPath -RequireCell 0x2BE3A9 -FreshSeconds 5 -Details @{
    plugin=$plugin; localID=$LocalID; editorID=$EditorID; expectWorn=[bool]$ExpectWorn
}
function Capture-Transition([string]$Label, [string]$Target) {
    $mark = Get-LogMark
    Command 'cgf "SuitProtocolNative.ToggleManual"'
    $state = Get-GameState
    if (!$state.loaded -or $state.snapshotStale) { throw 'Stale gameplay before motion capture.' }
    $capture = Invoke-Input capture @('--path',"$prefix-$Label.png",'--frames','14','--interval-ms','400','--timeout-ms','20000')
    Write-JsonFile "$prefix-$Label.json" $capture
    if (!$capture.completed -or @($capture.frames).Count -ne 14) { throw "Incomplete $Label capture." }
    $null = Wait-PlayerSettled $Target -NoPending
    $events = Since $mark
    Assert-SuitObservation "$Label helmet" ($events -match "applied helmet $runtimeID .*'OSF_SceneProp'") $events
}
try {
    $prefix = $script:SuitCheck.Path
    Command @('cgf "Game.ForceThirdPerson"', 'player.setav 000B120B 0', 'player.setav 000B120D 0')
    $mark = Get-LogMark
    $trace = Get-LogMark $script:pap
    Command ('cgf "SuitProtocolHelmetTest.Equip" "' + $plugin + '" ' + $LocalID)
    $fixture = Wait-Observed 'modded helmet equipped' { Since $trace $script:pap } {
        param($s) $s.Contains("[SuitHelmetTest] plugin=$plugin local=$LocalID helmet=")
    } 8
    Write-SuitObservation 'fixture' $fixture
    Command @('cgf "SuitProtocolNative.ForceReconciliation"', "player.setangle z $FrontAngle")
    $null = Wait-PlayerSettled SEALED -NoPending
    Command 'cgf "SuitProtocolNative.DebugDumpHelmet"'
    $matchHelmet = "diagnostic: helmet ([0-9a-fA-F]{8}) '$([regex]::Escape($EditorID))'"
    $observed = Wait-Observed 'helmet identity and model' { Since $mark } {
        param($s) $s -match $matchHelmet -and $s -match 'model alignment:'
    } 5
    $runtimeID = [regex]::Match($observed,$matchHelmet).Groups[1].Value
    Write-SuitObservation 'selection' $observed
    if ($ExpectWorn) {
        Assert-SuitObservation 'worn model selected' ($observed -match 'model alignment: worn shell;') $observed
    }
    $null = Save-Capture "$attempt-$name-worn"
    Capture-Transition 'remove' 'UNSEALED'
    Command "player.setangle z $StowAngle" 0.4
    $stow = Get-LogMark
    Command 'cgf "SuitProtocolNative.DebugDumpHelmet"'
    $null = Wait-Observed 'visible belt proxy' { Since $stow } { param($s) $s -match 'proxy=present location=stow desiredVisible=true' } 5
    $null = Save-Capture "$attempt-$name-belt"
    $events = Since $mark
    Assert-SuitObservation 'belt helmet' ($events -match "applied helmet $runtimeID .*'SuitProtocol_HelmetProxy'") $events
    Command "player.setangle z $FrontAngle" 0.4
    Capture-Transition 'equip' 'SEALED'
    $null = Save-Capture "$attempt-$name-restored"
    Write-Host "Compare the helmet shape and materials in $prefix*"
} catch {
    Set-SuitCheckFailure $_
    throw
} finally { Complete-SuitCheck }
