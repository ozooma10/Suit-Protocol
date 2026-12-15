#requires -Version 7.2
param([Parameter(Mandatory)][string]$BenchDirectory, [switch]$DuringFade)
$ErrorActionPreference = 'Stop'
$null = . (Join-Path $PSScriptRoot '../../tools/Test-Companion.ps1') -Action Status -BenchDirectory $BenchDirectory
. (Join-Path $PSScriptRoot 'Harness.ps1') -DefinitionsOnly
$checkName = if ($DuringFade) { 'first-person-fade-reload' } else { 'first-person-reload' }
Start-SuitCheck -Name $checkName -SourcePath $PSCommandPath -RequireAutomatic
$changedMode = $false
try {
    $result.candidate = Read-JsonFile (Join-Path $script:Run.path 'payload.json')
    $null = Wait-Dump 'breathable=true mode=AUTOMATIC'
    $changedMode = $true
    Command 'cgf "OSFSettings.SetEnum" "osf.suit-protocol" "mode" "manual"'
    $null = Wait-Dump 'breathable=true mode=MANUAL'
    # Make vanilla disagree with both manual saves so a fallback cannot pass either case.
    Command @('player.additem 001E2B17 1','player.equipitem 001E2B17','cgf "Game.ForceFirstPerson"',
        'player.setav 000B120B 0','player.setav 000B120D 0',
        'cgf "SuitProtocolNative.RequestState" false 1 true')
    $null = Wait-PlayerSettled UNSEALED -NoPending
    $save = 'SPFirstPersonReload' + [guid]::NewGuid().ToString('N')
    Save-PrivateGame $save
    $result.save = $save
    Record 'private-sfs-and-sidecar-written'

    $route = "OSF scene 'suitprotocol\.helmet_1p_equip' -> handle (0x(?!00000000)[0-9a-f]+) actor=00000014"
    $helmetBind = "\[GeometryFade\] 'SpaceSuit_Constellation_Helmet_GO[^']*' geometry [0-9a-f]+ bound and re-registered to Model ([0-9a-f]{8})"
    $mark = Get-LogMark
    Command 'cgf "SuitProtocolNative.RequestState" true 1'
    $started = Wait-Observed 'first-person equip before reload' { Since $mark } { param($text) $text -match $route } 10
    $result.interruptedScene = [regex]::Match($started, $route).Groups[1].Value
    $active = Get-Dump
    if ($active -notmatch 'phase=SEALING .*active=true' -or
        $active -notmatch ('active handle=' + [Convert]::ToUInt32($result.interruptedScene.Substring(2),16) + ' committed=false\b')) {
        throw 'The player equip did not remain active and uncommitted before the load.'
    }
    $loadMark = Get-LogMark
    if ($DuringFade) {
        # The fade lasts 300 ms. Tail only new bytes so that waiting for its
        # first successful renderer binding doesn't consume that interval.
        $stream = [IO.File]::Open($script:log, 'Open', 'Read', [IO.FileShare]::ReadWrite -bor [IO.FileShare]::Delete)
        try {
            $stream.Position = $stream.Length
            $reader = [IO.StreamReader]::new($stream)
            $clock = [Diagnostics.Stopwatch]::StartNew()
            $observed = Since $loadMark
            while ($observed -notmatch $helmetBind) {
                if ($clock.Elapsed.TotalSeconds -ge 10) { throw 'The interrupted helmet did not enter its fade.' }
                Start-Sleep -Milliseconds 10
                $observed += $reader.ReadToEnd()
            }
            $result.interruptedModel = $Matches[1]
        } finally { $stream.Dispose() }
    }
    Command ('load ' + $save)
    $null = Wait-Observed 'new load reconciliation after scene interruption' { Since $loadMark } {
        param($text) $text -match '\[Command\] LoadReconciliation'
    } 45
    if ((Since $mark) -match ('\[FirstPerson\] scene ' + $result.interruptedScene + ' ended cause=0')) {
        throw 'The first scene finished normally before the private save was restored.'
    }
    if ($DuringFade) {
        $interruption = Since $loadMark
        if ($interruption -match ('\[FirstPerson\] scene ' + $result.interruptedScene + ' committed') -or
            $interruption -notmatch ('released private renderer Model ' + $result.interruptedModel + '\b')) {
            throw 'The load did not interrupt the bound fade before commit and release its private model.'
        }
        Record 'bound-helmet-fade-interrupted-and-private-model-released'
    }
    $null = Wait-PlayerSettled UNSEALED -NoPending
    $mark = Get-LogMark
    Command 'cgf "SuitProtocolNative.DebugDumpHelmet"'
    $null = Wait-Observed 'saved stow overrides the visible vanilla helmet' { Since $mark } {
        param($s) $s -match '\[Presentation 00000014\] visual=UNSEALED .*override=UNSEALED suitShown=true vanillaSealed=true'
    } 8
    Record 'in-flight-first-person-equip-replaced-by-saved-unsealed-state'

    Command 'cgf "Game.ForceFirstPerson"'
    $mark = Get-LogMark
    Command 'cgf "SuitProtocolNative.RequestState" true 1'
    $text = Wait-Observed 'new first-person equip after reload' { Since $mark } { param($s) $s -match $route } 10
    $result.replacementScene = [regex]::Match($text, $route).Groups[1].Value
    $tag = '\[FirstPerson\] scene ' + $result.replacementScene
    $null = Wait-Observed 'replacement helmet geometry binds and scene finishes' { Since $mark } {
        param($s) $s -match $helmetBind -and
            $s -match ($tag + ' committed') -and $s -match ($tag + ' ended cause=0')
    } 20
    $null = Wait-PlayerSettled SEALED -NoPending
    Record 'subsequent-first-person-equip-completes'

    Command 'player.setav 000B120B 1'
    $result.sealedSave = 'SPManualSealed' + [guid]::NewGuid().ToString('N')
    Save-PrivateGame $result.sealedSave
    Command 'cgf "SuitProtocolNative.RequestState" false 1 true'
    $null = Wait-PlayerSettled UNSEALED -NoPending
    $loadMark = Get-LogMark
    Command ('load ' + $result.sealedSave)
    $null = Wait-Observed 'load the worn helmet save' { Since $loadMark } {
        param($s) $s -match '\[Command\] LoadReconciliation'
    } 45
    $state = Wait-PlayerSettled SEALED -NoPending
    if ($state -notmatch 'breathable=true mode=MANUAL') { throw 'Expected Manual mode in breathable air.' }
    $mark = Get-LogMark
    Command 'cgf "SuitProtocolNative.DebugDumpHelmet"'
    $null = Wait-Observed 'saved helmet overrides vanilla auto-hide' { Since $mark } {
        param($s) $s -match '\[Presentation 00000014\] visual=SEALED .*override=SEALED suitShown=true vanillaSealed=false'
    } 8
    Record 'manual-reload-keeps-helmet-on-with-vanilla-auto-hide' $loadMark
} catch { Set-SuitCheckFailure $_; throw } finally {
    Complete-SuitCheck -Cleanup {
        Command 'cgf "Game.ForceThirdPerson"'
        if ($changedMode) {
            Command 'cgf "OSFSettings.SetEnum" "osf.suit-protocol" "mode" "automatic"'
            $null = Wait-Dump 'mode=AUTOMATIC'
        }
    }
}
