#requires -Version 7.2
# Run only after Test-Arrival Start and staging SuitProtocolAcceptance.pex.
# Background mailbox commands only; no keyboard, mouse, or focus operations.
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'Harness.ps1') -FixtureBackend Arrival
$results = [Collections.Generic.List[object]]::new()
$phase = 'setup'

function Probe([string]$Name) { $text = Get-Dump; Write-SuitObservation $Name $text; $text }
function Check([string]$Name, [bool]$Passed, [string]$Evidence) {
    $results.Add(@{name=$Name;passed=$Passed;evidence=$Evidence})
    Assert-SuitObservation $Name $Passed $Evidence
}
function Endpoint([string]$Name, [string]$State, [int]$Fallbacks, [string]$Override = 'NONE') {
    $sample = Wait-Observed $Name { Get-Dump } {
        param($s)
        (Test-PlayerSettled $s $State -NoPending) -and
            $s -match "override=$Override active=false helmetHold=false" -and
            $s -match '\[ProtocolDump\] active=NONE'
    } 16
    Check $Name ($sample -match "fallbacks=$Fallbacks ") $sample
}
Start-SuitCheck -Name 'deferral-results' -SourcePath $PSCommandPath -RequireCell 0x2BE3A9
try {
    Command @('cgf "Game.ForceThirdPerson"','player.additem 000476C4 1','player.equipitem 000476C4') 1
    Command @('cgf "SuitProtocolAcceptance.DrawWeapon"') 2
    $sample = Probe 'drawn-weapon'
    Check 'Native drawn weapon blocks motion' ($sample -match 'blocker=WEAPON_DRAWN' -and $sample -match 'deferral=WEAPON_DRAWN') $sample
    $phase = 'weapon release'
    Command @('player.setav ActorShouldHideSpacesuitHelmetCosmeticBreathable_AV 1') 0.7
    $sample = Probe 'weapon-pending'
    Check 'Drawn weapon defers removal without starting it' ($sample -match 'phase=SEALED.*desired=UNSEALED.*active=false' -and $sample -match 'pending target=UNSEALED' -and $sample -match 'deferral=WEAPON_DRAWN') $sample
    $null = Save-Capture 'deferral-weapon-pending'
    Command @('cgf "SuitProtocolAcceptance.HolsterWeapon"') 0.5
    Endpoint 'Holstering completes animated removal' 'UNSEALED' 0

    $phase = 'weapon timeout'
    Command @('player.setav ActorShouldHideSpacesuitHelmetCosmeticBreathable_AV 0')
    Endpoint 'Prepare sealed endpoint for timeout' 'SEALED' 0
    Command @('cgf "SuitProtocolAcceptance.DrawWeapon"') 1.5
    Command @('player.setav ActorShouldHideSpacesuitHelmetCosmeticBreathable_AV 1') 6
    Endpoint 'Drawn-weapon timeout swaps instantly' 'UNSEALED' 1
    Command @('cgf "SuitProtocolAcceptance.HolsterWeapon"') 0.5
    Endpoint 'Timeout leaves no late scene' 'UNSEALED' 1

    $phase = 'competing scene'
    Command @('cgf "SuitProtocolAcceptance.BeginOtherScene"') 0.5
    Command @('player.setav ActorShouldHideSpacesuitHelmetCosmeticBreathable_AV 0') 0.7
    $sample = Probe 'external-scene-pending'
    Check 'Competing scene defers equip' ($sample -match 'pending target=SEALED' -and $sample -match 'deferral=EXTERNAL_SCENE' -and $sample -match 'active=false') $sample
    Command @('cgf "SuitProtocolAcceptance.EndOtherScene"')
    Endpoint 'Equip recovers after competing scene ends' 'SEALED' 1

    $phase = 'manual countermand'
    Command @('player.setav ActorShouldHideSpacesuitHelmetCosmeticBreathable_AV 1') 3
    $sample = Probe 'post-head-cue'
    Check 'Countermand begins after head removal committed' ($sample -match 'phase=UNSEALING.*visual=UNSEALED.*active=true' -and $sample -match 'committed=true') $sample
    Command @('cgf "SuitProtocolNative.ToggleManual"')
    Endpoint 'Manual countermand reseals cleanly' 'SEALED' 1 'SEALED'
    $sample = Probe 'manual-override-held'
    Check 'Manual seal holds against unchanged indoor policy' ($sample -match 'policy=UNSEALED' -and $sample -match 'override=SEALED active=false') $sample

    $phase = 'area reset'
    Command @('coc CityCydoniaMainLevel') 12
    Endpoint 'Area change clears override and removes helmet' 'UNSEALED' 1
    $null = Save-Capture 'deferral-area-reset'

    $phase = 'unfitted helmet'
    Command @('player.additem 0016640f 1','player.equipitem 0016640f') 0.7
    Command @('player.setav ActorShouldHideSpacesuitHelmetCosmeticBreathable_AV 0') 0.5
    Endpoint 'Unfitted helmet seals instantly' 'SEALED' 2
    Command @('player.setav ActorShouldHideSpacesuitHelmetCosmeticBreathable_AV 1') 0.5
    Endpoint 'Unfitted helmet unseals instantly' 'UNSEALED' 3
    Command @('cgf "SuitProtocolNative.DebugDumpHelmet"')
    $null = Save-Capture 'deferral-unfitted-endpoint'
    $phase = 'complete'
} catch { Set-SuitCheckFailure $_; throw } finally {
    Complete-SuitCheck -Cleanup {
    $script:SuitCheck.Result.scenario = @{phase=$phase; passed=($phase -eq 'complete'); cases=@($results.ToArray());
      input='background console mailbox only'; policyStimulus='inventory hiding preference changes; area reset uses real cell change';
      excluded=@('physical hotkey input','natural arrival while weapon drawn','door reversal while deferred','dialogue/combat/furniture/jetpack deferrals','continuous motion quality')
    }
    }
}
