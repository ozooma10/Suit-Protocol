#requires -Version 7.2
param([Parameter(Mandatory)][string]$BenchDirectory)
$ErrorActionPreference = 'Stop'
$null = . (Join-Path $PSScriptRoot '../../tools/Test-Companion.ps1') -Action Status -BenchDirectory $BenchDirectory
. (Join-Path $PSScriptRoot 'Harness.ps1') -DefinitionsOnly
Start-SuitCheck -Name 'deferred-ground-crew-fit' -SourcePath $PSCommandPath -RequireAutomatic
try {
    $result.candidate = Read-JsonFile (Join-Path $script:Run.path 'payload.json')
    Command 'cgf "Game.ForceThirdPerson"'
    $null = Wait-Dump 'breathable=true mode=AUTOMATIC'
    $mark = Get-LogMark
    Command @('player.additem 002392B4 1','player.equipitem 002392B4')
    $pattern = "\[HelmetFit\] geometric worker '([^']*spacesuit_groundcrew_01_helmet_go\.nif[^']*)' ([\d.]+) ms, matched=true"
    $text = Wait-Observed 'real Ground Crew geometric match' { Since $mark } { param($s) $s -match $pattern } 30
    $finished = [regex]::Match($text, $pattern)
    $result.assetKey = $finished.Groups[1].Value
    $result.workerMs = [double]::Parse($finished.Groups[2].Value, [cultureinfo]::InvariantCulture)
    $budget = if ($env:SUIT_PROFILE_BUDGETS) { $env:SUIT_PROFILE_BUDGETS } else { Join-Path $repo 'test/performance-budgets.json' }
    $result.workerBudgetMs = (Get-Content -LiteralPath $budget -Raw | ConvertFrom-Json).live.ground_crew_worker_ms
    if ($result.workerBudgetMs -le 0) { throw 'Missing or invalid Ground Crew worker budget.' }
    Record 'geometric-worker-completed'

    Command 'cgf "SuitProtocolNative.RequestState" false 1 true'
    $null = Wait-PlayerSettled UNSEALED -NoPending
    $mark = Get-LogMark
    Command 'cgf "SuitProtocolNative.RequestState" true 1'
    $null = Wait-PlayerSettled SEALED -NoPending
    $events = Since $mark
    $start = [regex]::Match($events, "OSF scene 'suitprotocol\.route\.helmet\.stowed_to_head(?:\.heller)?' -> handle (0x(?!00000000)[0-9a-f]+) actor=00000014")
    if (!$start.Success) { throw 'The player did not start the fitted equip route.' }
    $result.scene = $start.Groups[1].Value
    if ($events -notmatch ("\[HelmetFit\] scene " + [regex]::Escape($result.scene) + ' applied runtime-icp actor=00000014')) {
        throw 'The equip cue did not apply the completed Ground Crew fit to the player.'
    }
    Record 'completed-worker-fit-applied-to-player-scene'
    if ($result.workerMs -gt $result.workerBudgetMs) {
        throw "Ground Crew fit took $($result.workerMs) ms on the worker; budget $($result.workerBudgetMs) ms."
    }
} catch { Set-SuitCheckFailure $_; throw } finally { Complete-SuitCheck }
