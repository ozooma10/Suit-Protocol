#requires -Version 7.2
[CmdletBinding()]
param(
    [Parameter(Mandatory)][ValidateRange(1,16777215)][int]$LocalID,
    [Parameter(Mandatory)][string]$EditorID,
    [switch]$ExpectWorn,
    [switch]$VanillaControl,
    [int]$FrontAngle = 215,
    [int]$StowAngle = 35
)
. (Join-Path $PSScriptRoot 'Harness.ps1')
if (!$script:Run['helmetPlugin']) { throw 'Start Test-Companion with -HelmetPlugin and -CandidateData first.' }
if ($VanillaControl -and $ExpectWorn) { throw 'The vanilla control must use its dropped model.' }
$plugin = if ($VanillaControl) { 'Starfield.esm' } else { $script:Run.helmetPlugin }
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
    $before = Get-LogMark
    Command 'cgf "SuitProtocolNative.DebugDumpHelmet"'
    $prior = Wait-Observed 'starting helmet' { Since $before } {
        param($s) $s -match 'diagnostic: (proxy=|no equipped helmet)'
    } 5
    $mark = Get-LogMark
    $trace = Get-LogMark $script:pap
    Command ('cgf "SuitProtocolHelmetTest.Equip" "' + $plugin + '" ' + $LocalID)
    $fixture = Wait-Observed 'modded helmet equipped' { Since $trace $script:pap } {
        param($s) $s -match [regex]::Escape("[SuitHelmetTest] plugin=$plugin local=$LocalID helmet=")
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
    } elseif ($VanillaControl) {
        Assert-SuitObservation 'vanilla control uses dropped model' (
            $observed -notmatch 'model alignment: worn shell;' -and $observed -match "model alignment: .*ground='[^']+\.nif'"
        ) $observed
    }
    $null = Save-Capture "$attempt-$name-worn"
    Capture-Transition 'remove' 'UNSEALED'
    Command "player.setangle z $StowAngle" 0.4
    $stow = Get-LogMark
    Command 'cgf "SuitProtocolNative.DebugDumpHelmet"'
    $visible = Wait-Observed 'visible belt proxy' { Since $stow } {
        param($s) $s -match "diagnostic: helmet $runtimeID " -and $s -match 'proxy=present location=stow desiredVisible=true'
    } 5
    $null = Save-Capture "$attempt-$name-belt"
    $events = Since $mark
    # Repeating a cycle on the same item can reuse its already skinned proxy.
    if ($prior -match "diagnostic: helmet $runtimeID " -and $prior -match 'proxy=present' -and
        $events -notmatch "applied helmet .*'SuitProtocol_HelmetProxy'") {
        Write-SuitObservation 'reused belt proxy' ($prior + $visible)
        Record 'reused belt proxy'
    } else {
        Assert-SuitObservation 'belt helmet' ($events -match "applied helmet $runtimeID .*'SuitProtocol_HelmetProxy'") $events
    }
    Command "player.setangle z $FrontAngle" 0.4
    Capture-Transition 'equip' 'SEALED'
    $null = Save-Capture "$attempt-$name-restored"
    Write-Host "Compare the helmet shape and materials in $prefix*"
} catch {
    Set-SuitCheckFailure $_
    throw
} finally { Complete-SuitCheck }
