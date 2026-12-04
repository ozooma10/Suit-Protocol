#requires -Version 7.2
param([Parameter(Mandatory)][string]$BenchDirectory,
    [ValidateSet('Equip','Remove')][string]$Direction = 'Remove',
    [ValidateSet('Complete','BeforeCommit','AfterCommit')][string]$Case = 'Complete')
$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path (Join-Path $PSScriptRoot '../../..')).Path
$null = . (Join-Path $repo 'tools/Test-Companion.ps1') -Action Status -BenchDirectory $BenchDirectory
if (!$script:Run.firstPersonCandidate) { throw 'First-person private fixture required.' }
. (Join-Path $repo 'test/game/Harness.ps1') -DefinitionsOnly
$equip = $Direction -eq 'Equip'
$startState = if ($equip) { 'UNSEALED' } else { 'SEALED' }
$endState = if ($equip) { 'SEALED' } else { 'UNSEALED' }
$startPlacement = if ($equip) { 'stow desiredVisible=true' } else { 'stashed desiredVisible=false' }
$commitPhase = if ($equip) { 3 } else { 2 }
Start-SuitCheck -Name "first-person-$Direction-$Case" -RequireCell 0x2BE3A9 -SourcePath $PSCommandPath
try {
    Command @('player.additem 001E2B17 1','player.equipitem 001E2B17','player.setvalue B120B 0',
        'cgf "SuitProtocolNative.SetEnvironmentState" 1',('cgf "SuitProtocolNative.RequestState" ' + (!$equip).ToString().ToLowerInvariant() + ' 2 true'),
        'cgf "Game.ForceFirstPerson"')
    $result.before = Wait-PlayerSettled $startState -NoPending
    $mark = Get-LogMark
    Command 'cgf "SuitProtocolNative.DebugDumpHelmet"'
    $result.initialProxy = Wait-Observed 'equipped Constellation helmet and expected hip placement' { Since $mark } {
        param($s) $s -match 'equipped ARMO 001E2B17' -and $s -match "location=$startPlacement cachedTarget='C_Hips'"
    } 8
    $tag = "$attempt-$Direction-$Case"
    $result.beforeCapture = Save-Capture "$tag-before"
    $mark = Get-LogMark
    Command 'cgf "SuitProtocolNative.ToggleManual"'
    if ($Case -eq 'Complete') {
        $window = Invoke-Input status
        $count = [Math]::Min(35,[Math]::Floor(480MB / (($window.clientWidth + 32) * ($window.clientHeight + 64) * 4)))
        if ($count -lt 10) { throw 'Insufficient capture capacity for the helmet sequence.' }
        $result.motion = Invoke-Input capture @('--path',(Join-Path $script:Run.path "$tag-motion.png"),
            '--frames',[string]$count,'--interval-ms',[string][int](6500 / ($count - 1)),'--timeout-ms','15000')
        if (!$result.motion.completed -or $result.motion.frames.Count -ne $count) { throw 'Incomplete capture.' }
        $null = Wait-Observed 'accepted idle, pickup, handoff and completion' { Since $mark } {
            param($s) $s -match '(?s)\[FirstPerson\].*VM phase=1.*VM phase=2.*VM phase=3.*VM phase=4'
        } 8
        Command 'cgf "Game.ForceThirdPerson"'
    } else {
        $phase = if ($Case -eq 'BeforeCommit') { $commitPhase - 1 } else { $commitPhase }
        $null = Wait-Observed "first-person phase $phase" { Since $mark } { param($s) $s -match "VM phase=$phase" } 8
        if ($equip -and $Case -eq 'BeforeCommit') {
            $inHandMark = Get-LogMark
            Command 'cgf "SuitProtocolNative.DebugDumpHelmet"'
            $result.inHandProxy = Wait-Observed 'hip copy hidden during first-person lift' { Since $inHandMark } {
                param($s) $s -match "location=stashed desiredVisible=false cachedTarget='C_Hips'"
            } 3
        }
        Command 'cgf "Game.ForceThirdPerson"'
        $null = Wait-Observed 'idle cancelled after view change' { Since $mark } { param($s) $s -match 'VM phase=-1' } 8
        if ($Case -eq 'BeforeCommit' -and (Since $mark) -match "VM phase=$commitPhase") { throw 'View change missed the pre-commit window.' }
    }
    $expected = if ($Case -eq 'BeforeCommit') { $startState } else { $endState }
    $result.after = Wait-PlayerSettled $expected -NoPending
    $proxyMark = Get-LogMark
    Command 'cgf "SuitProtocolNative.DebugDumpHelmet"'
    $placement = if ($expected -eq 'SEALED') { 'stashed desiredVisible=false' } else { 'stow desiredVisible=true' }
    $result.proxy = Wait-Observed 'equipped armor and settled hip placement' { Since $proxyMark } {
        param($s) $s -match 'equipped ARMO 001E2B17' -and $s -match "location=$placement cachedTarget='C_Hips'"
    } 8
    $result.endpointCapture = Save-Capture "$tag-third-person"
    Record "$Case native endpoint and captures"
} catch { Set-SuitCheckFailure $_; throw } finally { Complete-SuitCheck }
