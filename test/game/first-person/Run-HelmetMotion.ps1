#requires -Version 7.2
param([Parameter(Mandatory)][string]$BenchDirectory,
    [ValidateSet('Equip','Remove')][string]$Direction = 'Remove',
    [ValidatePattern('^[0-9A-Fa-f]{8}$')][string]$Helmet = '001E2B17',
    [ValidateSet('Complete','BeforeCommit','AfterCommit','SwapInHand')][string]$Case = 'Complete',
    [ValidatePattern('^[0-9A-Fa-f]{8}$')][string]$ReplacementHelmet)
$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path (Join-Path $PSScriptRoot '../../..')).Path
$null = . (Join-Path $repo 'tools/Test-Companion.ps1') -Action Status -BenchDirectory $BenchDirectory
if (!$script:Run.firstPersonCandidate) { throw 'First-person private fixture required.' }
. (Join-Path $repo 'test/game/Harness.ps1') -DefinitionsOnly
$equip = $Direction -eq 'Equip'
$startState = if ($equip) { 'UNSEALED' } else { 'SEALED' }
$endState = if ($equip) { 'SEALED' } else { 'UNSEALED' }
$startPlacement = if ($equip) { 'stow desiredVisible=true' } else { 'stashed desiredVisible=false' }
$sceneId = if ($equip) { 'suitprotocol.helmet_1p_equip' } else { 'suitprotocol.helmet_1p_remove' }
$escapedScene = [regex]::Escape($sceneId)
if ($Case -eq 'SwapInHand' -and (!$ReplacementHelmet -or $ReplacementHelmet -eq $Helmet)) {
    throw 'SwapInHand needs a different ReplacementHelmet.'
}
Start-SuitCheck -Name "first-person-$Helmet-$Direction-$Case" -RequireCell 0x2BE3A9 -SourcePath $PSCommandPath
try {
    $null = Wait-Dump 'breathable=true'
    Command @("player.additem $Helmet 1","player.equipitem $Helmet",'player.setvalue B120B 0',
        ('cgf "SuitProtocolNative.RequestState" ' + (!$equip).ToString().ToLowerInvariant() + ' 1 true'),
        'cgf "Game.ForceFirstPerson"')
    $result.before = Wait-PlayerSettled $startState -NoPending
    $mark = Get-LogMark
    Command 'cgf "SuitProtocolNative.DebugDumpHelmet"'
    $result.initialProxy = Wait-Observed 'equipped test helmet and expected hip placement' { Since $mark } {
        param($s) $s -match "equipped ARMO $Helmet" -and $s -match "location=$startPlacement cachedTarget='C_Hips'"
    } 8
    $tag = "$attempt-$Helmet-$Direction-$Case"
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
        $null = Wait-Observed 'accepted 1P OSF scene, appearance, commit and completion' { Since $mark } {
            param($s) $s -match "OSF scene '$escapedScene' -> handle (0x(?!00000000)[0-9a-f]+) actor=00000014" -and
                $s -match '\[HelmetFit\] scene 0x[0-9a-f]+ applied .+ actor=00000014 \(1P\)' -and
                $s -match '\[FirstPerson\] scene 0x[0-9a-f]+ committed' -and
                $s -match '\[FirstPerson\] scene 0x[0-9a-f]+ ended cause=0'
        } 10
        Command 'cgf "Game.ForceThirdPerson"'
    } elseif ($Case -eq 'SwapInHand') {
        $null = Wait-Observed 'original helmet in hand (1P)' { Since $mark } {
            param($s) $s -match '\[HelmetFit\] scene 0x[0-9a-f]+ applied .+ actor=00000014 \(1P\)'
        } 8
        Command @("player.additem $ReplacementHelmet 1","player.equipitem $ReplacementHelmet")
        $null = Wait-Observed '1P scene stopped on equipment change' { Since $mark } {
            param($s) $s -match '\[FirstPerson\] stopping scene 0x[0-9a-f]+' -or $s -match '\[FirstPerson\] scene 0x[0-9a-f]+ ended cause=[12]'
        } 8
        Command 'cgf "Game.ForceThirdPerson"'
        $dump = Wait-Observed 'replacement armor settled' { Get-Dump } {
            param($s) (Test-PlayerSettled $s SEALED -NoPending) -or (Test-PlayerSettled $s UNSEALED -NoPending)
        } 8
        $endState = if (Test-PlayerSettled $dump SEALED -NoPending) { 'SEALED' } else { 'UNSEALED' }
    } else {
        if ($Case -eq 'BeforeCommit') {
            if ($equip) {
                $null = Wait-Observed '1P equip started with helmet in hand' { Since $mark } {
                    param($s) $s -match '\[HelmetFit\] scene 0x[0-9a-f]+ applied .+ actor=00000014 \(1P\)'
                } 8
                $inHandMark = Get-LogMark
                Command 'cgf "SuitProtocolNative.DebugDumpHelmet"'
                $result.inHandProxy = Wait-Observed 'hip copy hidden during first-person lift' { Since $inHandMark } {
                    param($s) $s -match "location=stashed desiredVisible=false cachedTarget='C_Hips'"
                } 3
            } else {
                $null = Wait-Observed '1P removal started before head release' { Since $mark } {
                    param($s) $s -match "OSF scene '$escapedScene' -> handle 0x(?!00000000)[0-9a-f]+ actor=00000014"
                } 8
            }
        } else {
            $null = Wait-Observed '1P scene reached commit cue' { Since $mark } {
                param($s) $s -match '\[FirstPerson\] scene 0x[0-9a-f]+ committed'
            } 8
        }
        $started = Since $mark
        if ($started -notmatch "OSF scene '$escapedScene' -> handle (0x(?!00000000)[0-9a-f]+) actor=00000014") {
            throw 'Missing player scene for the camera switch.'
        }
        $handle = $Matches[1]
        $switchMark = Get-LogMark
        Command 'cgf "Game.ForceThirdPerson"'
        if ($equip -and $Case -eq 'AfterCommit') {
            # The helmet is already on the head. There is no prop left to transfer.
            $null = Wait-Observed 'committed equip stops on view change' { Since $switchMark } {
                param($s) $s -match "\[FirstPerson\] stopping scene $handle\b" -or
                    $s -match "\[FirstPerson\] scene $handle ended cause=[12]"
            } 8
        } else {
            $committed = ($Case -eq 'AfterCommit').ToString().ToLowerInvariant()
            $null = Wait-Observed 'same scene hands off to third person' { Since $switchMark } {
                param($s) $s -match "perspective handoff scene $handle .*1P->3P committed=$committed\)"
            } 8
            Record "$Direction $Case transferred $handle to third person"
        }
    }
    $expected = $endState
    $result.after = Wait-PlayerSettled $expected -NoPending
    $proxyMark = Get-LogMark
    Command 'cgf "SuitProtocolNative.DebugDumpHelmet"'
    $placement = if ($expected -eq 'SEALED') { 'stashed desiredVisible=false' } else { 'stow desiredVisible=true' }
    $finalHelmet = if ($Case -eq 'SwapInHand') { $ReplacementHelmet } else { $Helmet }
    $result.proxy = Wait-Observed 'equipped armor and settled hip placement' { Since $proxyMark } {
        param($s) $s -match "equipped ARMO $finalHelmet" -and $s -match "location=$placement cachedTarget='C_Hips'"
    } 8
    $result.endpointCapture = Save-Capture "$tag-third-person"
    Record "$Case native endpoint and captures"
} catch { Set-SuitCheckFailure $_; throw } finally { Complete-SuitCheck }
