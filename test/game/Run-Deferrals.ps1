#requires -Version 7.2
# Run only after Test-Arrival Start and staging SuitProtocolAcceptance.pex.
# Background mailbox commands only; no keyboard, mouse, or focus operations.
$ErrorActionPreference = 'Stop'
$runner = Join-Path $PSScriptRoot '..\..\tools\Test-Arrival.ps1'
$repo = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..\..'))
$run = Get-Content (Join-Path $repo 'build\arrival-acceptance\run.json') -Raw | ConvertFrom-Json
$logPath = Join-Path ([Environment]::GetFolderPath('MyDocuments')) 'My Games\Starfield\SFSE\Logs\Suit Protocol.log'
$results = [Collections.Generic.List[object]]::new()
$phase = 'setup'
Copy-Item -LiteralPath $PSCommandPath -Destination $run.path
function Command([string[]]$Text, [double]$Wait = 0) {
    & $runner -Action Command -Commands $Text -WaitSeconds $Wait | Out-Null
}
function Probe([string]$Name) {
    $old = @(Get-Content -LiteralPath $logPath).Count
    Command @('cgf "SuitProtocolNative.DebugDumpProtocol"')
    $timer = [Diagnostics.Stopwatch]::StartNew()
    do {
        $lines = @(Get-Content -LiteralPath $logPath | Select-Object -Skip $old)
        if ($lines -match 'ship inSpace=.*vanillaHidePreferenceAV') { break }
        Start-Sleep -Milliseconds 100
    } while ($timer.Elapsed.TotalSeconds -lt 3)
    $text = $lines -join "`n"
    if ($text -notmatch '\[ProtocolDump\] state') { throw "Fresh protocol observation missing: $Name" }
    Add-Content -LiteralPath (Join-Path $run.path 'deferral-observations.jsonl') -Value (@{
        at=[DateTimeOffset]::Now.ToString('o'); name=$Name; text=$text
    } | ConvertTo-Json -Compress)
    return $text
}
function Check([string]$Name, [bool]$Passed, [string]$Evidence) {
    $results.Add(@{name=$Name;passed=$Passed;evidence=$Evidence})
    if (!$Passed) { throw "FAILED: $Name" }
    Write-Output "PASS: $Name"
}
function Endpoint([string]$Name, [string]$State, [int]$Fallbacks, [string]$Override = 'NONE') {
    $timer = [Diagnostics.Stopwatch]::StartNew()
    do {
        $sample = Probe $Name
        if ($sample -match "phase=$State stable=$State desired=$State visual=$State" -and
            $sample -match "override=$Override active=false helmetHold=false" -and
            $sample -match '\[ProtocolDump\] active=NONE' -and
            $sample -match '\[ProtocolDump\] pending=NONE') { break }
        Start-Sleep -Milliseconds 600
    } while ($timer.Elapsed.TotalSeconds -lt 16)
    Check $Name ($sample -match "phase=$State stable=$State desired=$State visual=$State" -and
        $sample -match "override=$Override active=false helmetHold=false" -and
        $sample -match '\[ProtocolDump\] active=NONE' -and
        $sample -match '\[ProtocolDump\] pending=NONE' -and
        $sample -match "fallbacks=$Fallbacks ") $sample
}
try {
    $state = & $runner -Action Status | ConvertFrom-Json
    if (!$state.loaded -or $state.snapshotStale -or $state.cellFormId -ne 0x2BE3A9) { throw 'Fresh QASmoke fixture required.' }
    Command @('cgf "Game.ForceThirdPerson"','player.additem 000476C4 1','player.equipitem 000476C4') 1
    Command @('cgf "SuitProtocolAcceptance.DrawWeapon"') 2
    $sample = Probe 'drawn-weapon'
    Check 'Native drawn weapon blocks motion' ($sample -match 'blocker=WEAPON_DRAWN' -and $sample -match 'deferral=WEAPON_DRAWN') $sample
    $phase = 'weapon release'
    Command @('player.setav ActorShouldHideSpacesuitHelmetCosmeticBreathable_AV 1') 0.7
    $sample = Probe 'weapon-pending'
    Check 'Drawn weapon defers removal without starting it' ($sample -match 'phase=SEALED.*desired=UNSEALED.*active=false' -and $sample -match 'pending target=UNSEALED' -and $sample -match 'deferral=WEAPON_DRAWN') $sample
    & $runner -Action Capture -Name deferral-weapon-pending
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
    & $runner -Action Capture -Name deferral-area-reset

    $phase = 'unfitted helmet'
    Command @('player.additem 0016640f 1','player.equipitem 0016640f') 0.7
    Command @('player.setav ActorShouldHideSpacesuitHelmetCosmeticBreathable_AV 0') 0.5
    Endpoint 'Unfitted helmet seals instantly' 'SEALED' 2
    Command @('player.setav ActorShouldHideSpacesuitHelmetCosmeticBreathable_AV 1') 0.5
    Endpoint 'Unfitted helmet unseals instantly' 'UNSEALED' 3
    Command @('cgf "SuitProtocolNative.DebugDumpHelmet"')
    & $runner -Action Capture -Name deferral-unfitted-endpoint
    $phase = 'complete'
} finally {
    @{phase=$phase; passed=($phase -eq 'complete'); cases=@($results.ToArray());
      input='background console mailbox only'; policyStimulus='inventory hiding preference changes; area reset uses real cell change';
      excluded=@('physical hotkey input','natural arrival while weapon drawn','door reversal while deferred','dialogue/combat/furniture/jetpack deferrals','continuous motion quality')
    } | ConvertTo-Json -Depth 8 | Set-Content (Join-Path $run.path 'deferral-results.json')
}
