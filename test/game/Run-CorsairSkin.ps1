#requires -Version 7.2
[CmdletBinding()]
param(
    [ValidateSet('White','Stock')][string]$Skin = 'White',
    [int]$FrontAngle = 215,
    [int]$StowAngle = 35
)
. (Join-Path $PSScriptRoot 'Harness.ps1')
Start-SuitCheck -Name "corsair-$Skin" -SourcePath $PSCommandPath -RequireCell 0x2BE3A9 -FreshSeconds 5
function Capture-Transition([string]$Label, [string]$Target) {
    $mark = Get-LogMark
    Command 'cgf "SuitProtocolNative.ToggleManual"'
    $state = Get-GameState
    if (!$state.loaded -or $state.snapshotStale) { throw 'Stale gameplay before motion capture.' }
    $frames = 14
    $capture = Invoke-Input capture @('--path', "$prefix-$Label.png", '--frames',"$frames",'--interval-ms','400','--timeout-ms','20000')
    Write-JsonFile "$prefix-$Label.json" $capture
    if (!$capture.completed -or @($capture.frames).Count -ne $frames) { throw "Incomplete $Label capture." }
    $null = Wait-PlayerSettled $Target -NoPending
    $events = Since $mark
    Assert-SuitObservation "$Label scene skin" ($events -match "applied helmet 00066829 .*'OSF_SceneProp' \(AVM keywords=$expected\)") $events
}
try {
    if (!$script:Run.corsairSkin) { throw 'Start Test-Companion with -CorsairSkin first.' }
    $prefix = $script:SuitCheck.Path
    $white = $Skin -eq 'White'
    $expected = [int]$white
    Command @('cgf "Game.ForceThirdPerson"', 'player.setav 000B120B 0', 'player.setav 000B120D 0')
    $mark = Get-LogMark
    $trace = Get-LogMark $script:pap
    Command ('cgf "SuitProtocolCorsairTest.Equip" ' + $white.ToString().ToLowerInvariant())
    $fixture = Wait-Observed "one $Skin Corsair" { Since $trace $script:pap } {
        param($s) $s -match "\[SuitCorsairTest\] white=$white skin=.+ count=1"
    } 8
    Write-SuitObservation 'fixture' $fixture
    Command @('cgf "SuitProtocolNative.ForceReconciliation"', "player.setangle z $FrontAngle")
    $null = Wait-PlayerSettled SEALED -NoPending
    Command 'cgf "SuitProtocolNative.DebugDumpHelmet"'
    $observed = Wait-Observed 'equipped Corsair' { Since $mark } {
        param($s) $s -match 'diagnostic: helmet 00066829 ' -and $s -match 'model alignment:'
    } 5
    if ($script:Run['corsairNoWorld']) {
        Assert-SuitObservation 'missing world model and resolved shell' (
            $observed -match "equipped ARMO 00066829 .*ground=''" -and
            $observed -match "model alignment: worn shell; ground=''"
        ) $observed
    } else {
        Assert-SuitObservation 'normal world model' ($observed -match "equipped ARMO 00066829 .*ground='[^']+\.nif'") $observed
    }
    $null = Save-Capture "$attempt-corsair-$Skin-worn"
    Capture-Transition 'remove' 'UNSEALED'
    Command "player.setangle z $StowAngle" 0.4
    $stow = Get-LogMark
    Command 'cgf "SuitProtocolNative.DebugDumpHelmet"'
    $null = Wait-Observed 'visible belt proxy' { Since $stow } { param($s) $s -match 'proxy=present location=stow desiredVisible=true' } 5
    $null = Save-Capture "$attempt-corsair-$Skin-belt"
    $events = Since $mark
    Assert-SuitObservation 'belt skin' ($events -match "applied helmet 00066829 .*'SuitProtocol_HelmetProxy' \(AVM keywords=$expected\)") $events
    Command "player.setangle z $FrontAngle" 0.4
    Capture-Transition 'equip' 'SEALED'
    $null = Save-Capture "$attempt-corsair-$Skin-restored"
    Write-Host "Review the helmet color in $prefix*"
} catch {
    Set-SuitCheckFailure $_
    throw
} finally { Complete-SuitCheck }
