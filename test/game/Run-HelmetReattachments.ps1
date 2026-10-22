#requires -Version 7.2
[CmdletBinding()]
param(
    [string]$CasesPath = (Join-Path $PSScriptRoot 'helmet-fit-cases.json'),
    [ValidateRange(1,100)][int]$FirstPairs = 100
)
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'Harness.ps1')
Start-SuitCheck -Name 'helmet-reattachments'
function Dump {
    $line = @(Get-Content -LiteralPath $log).Count
    Command 'cgf "SuitProtocolNative.DebugDumpProtocol"'
    Command 'cgf "SuitProtocolNative.DebugDumpCompanion"'
    Wait-Observed 'both actor dumps' { Since $line } { param($s) $s -match '\[Follower\] state=' -and $s -match '\[ProtocolDump\] automatic' } 5
}
function Settled([bool]$Sealed) {
    $target = if ($Sealed) { 'SEALED' } else { 'UNSEALED' }
    $phase = if ($Sealed) { 2 } else { 0 }
    Wait-Observed "both actors $target" { Dump } { param($s)
        $s -match ("phase=$target stable=$target desired=$target visual=$target.*active=false helmetHold=false") -and
        $s -match ("\[Companion 00005986\] phase=$phase .*scene=0 hold=0 loaded=true")
    } 20
}
function Pair([bool]$Sealed, [int]$Reason = 1) {
    Command ('cgf "SuitProtocolNative.RequestState" ' + $Sealed.ToString().ToLowerInvariant() + " $Reason 50 0")
    Command ('cgf "SuitProtocolNative.DebugRequestCompanionState" 22918 ' + $Sealed.ToString().ToLowerInvariant())
}
function Motion([string]$Name, [int]$Interval) {
    $state = Get-GameState
    if (-not $state.loaded -or $state.snapshotStale) { throw 'Fresh native state required before capture.' }
    $capture = Invoke-Input 'capture' @('--path', (Join-Path $script:Run.path ($Name + '.png')), '--frames', '16', '--interval-ms', [string]$Interval, '--timeout-ms', '20000')
    if (-not $capture.completed -or @($capture.frames).Count -ne 16) { throw 'Incomplete motion capture.' }
    Write-JsonFile (Join-Path $script:Run.path ($Name + '-capture.json')) $capture
    return $capture
}
function CheckFits([int]$Line, [string]$Actor, [string]$Route, [string]$Fit, [int]$Count) {
    $events = Since $Line
    $starts = [regex]::Matches($events, ("OSF scene 'suitprotocol.route.helmet." + [regex]::Escape($Route) + "' -> handle (0x[0-9a-f]+) actor=" + $Actor))
    if ($starts.Count -ne 1) { throw "Expected one $Route start for $Actor, found $($starts.Count)." }
    $handle = $starts[0].Groups[1].Value
    $fits = [regex]::Matches($events, ("\[HelmetFit\] scene $handle applied (\w+) actor=(\w+)"))
    if ($fits.Count -ne $Count) { throw "$Actor $Route expected $Count attach fits, observed $($fits.Count)." }
    foreach ($entry in $fits) {
        if ($entry.Groups[1].Value -ne $Fit -or $entry.Groups[2].Value -ne $Actor) { throw 'Cross-actor or wrong model fit.' }
    }
    if ($events -match '\[E\]|ambiguous scene props|scene prop update failed|contract rejected|visual creation failed') { throw 'Runtime error during fitted scene.' }
    $script:SuitCheck.Result.fitChecks += @{actor=$Actor; route=$Route; fit=$Fit; scene=$handle; applications=$fits.Count}
}
$playerHelmet = '001E2B17'
$companionHelmet = '00104632'
try {
    $state = Get-GameState
    if (-not $state.loaded -or $state.snapshotStale -or $state.cellFormId -ne 0x2BE3A9) { throw 'Run after the companion regression in the owned QASmoke fixture.' }
    $result.session = $state
    $result.fitChecks = @()
    $cases = @(Get-Content -Raw -LiteralPath $CasesPath | ConvertFrom-Json)
    if ($cases.Count -lt 2) { throw 'Use at least two distinct measured fits for actor isolation.' }
    Copy-Item -LiteralPath $PSCommandPath -Destination (Join-Path $script:Run.path ($attempt + '-reattachments-runner.ps1'))
    Copy-Item -LiteralPath $CasesPath -Destination $script:Run.path
    # Keep the observed fixture camera. Forcing/toggling camera modes can inherit
    # an idle orbit or pitch and invalidate an otherwise complete capture.
    Command '00005986.moveto player 1.5 2 0'
    Command '00005986.setrestrained 1'
    foreach ($index in 0..([Math]::Min($cases.Count, $FirstPairs) - 1)) {
        $player = $cases[$index]
        $companion = $cases[($index + 1) % $cases.Count]
        $tag = "$attempt-fit-$index"
        $line = @(Get-Content -LiteralPath $log).Count
        Command 'cgf "SuitProtocolNative.DebugReleaseCompanion" 22918'
        $null = Wait-Observed 'released companion' { Dump } { param($s) $s -match 'no live session; saved binding 00000000' } 10
        Command @(('player.unequipitem ' + $playerHelmet), ('00005986.unequipitem ' + $companionHelmet))
        $playerHelmet = $player.formId
        $companionHelmet = $companion.formId
        Command ('player.additem ' + $playerHelmet + ' 1')
        Command ('player.equipitem ' + $playerHelmet)
        Command ('00005986.additem ' + $companionHelmet + ' 1')
        Command ('00005986.equipitem ' + $companionHelmet)
        Command 'player.setav B120B 0'
        Command 'player.setav B120D 0'
        Command 'cgf "SuitProtocolNative.ForceReconciliation"'
        Command 'cgf "SuitProtocolNative.SetEnvironmentState" 1'
        Command 'cgf "SuitProtocolNative.DebugBindCompanion" 22918'
        $null = Settled $true
        Command 'cgf "SuitProtocolNative.DebugDumpHelmet"'
        $null = Save-Capture ($tag + '-worn')
        $cycle = @(Get-Content -LiteralPath $log).Count
        Pair $false
        $null = Motion ($tag + '-remove') 700
        $null = Settled $false
        CheckFits $cycle '00000014' 'head_to_held' $player.fit 3
        CheckFits $cycle '00005986' 'head_to_held' $companion.fit 3
        $null = Save-Capture ($tag + '-stowed')
        $cycle = @(Get-Content -LiteralPath $log).Count
        Pair $true
        $null = Motion ($tag + '-equip') 450
        $null = Settled $true
        CheckFits $cycle '00000014' 'stowed_to_head' $player.fit 2
        CheckFits $cycle '00005986' 'stowed_to_head' $companion.fit 2
        $cycle = @(Get-Content -LiteralPath $log).Count
        Pair $false
        $null = Wait-Observed 'both helmets held before countermand' { Dump } { param($s)
            $s -match '\[ProtocolDump\] state .*active=true helmetHold=true' -and
            $s -match '\[Companion 00005986\] phase=3 .*holdingHelmet=true'
        } 12
        Pair $true
        $null = Motion ($tag + '-countermand') 450
        $null = Settled $true
        CheckFits $cycle '00000014' 'head_to_held' $player.fit 2
        CheckFits $cycle '00005986' 'head_to_held' $companion.fit 2
        CheckFits $cycle '00000014' 'held_to_head' $player.fit 1
        CheckFits $cycle '00005986' 'held_to_head' $companion.fit 1
        Record ("fits-$($player.formId)-and-$($companion.formId)") $line
    }
    # The automatic-style route and diagnostic hold complete the five player scenes.
    # Reconcile the worn baseline to release the manual override earned above;
    # external policy must not undo an explicit manual seal. Reconciliation also
    # releases the diagnostic environment override; restore the breathable fixture.
    Command 'cgf "SuitProtocolNative.ForceReconciliation"'
    Command 'cgf "SuitProtocolNative.SetEnvironmentState" 1'
    $null = Wait-Observed 'manual override released' { Dump } { param($s) $s -match 'override=NONE' } 5
    $line = @(Get-Content -LiteralPath $log).Count
    Pair $false 3
    $null = Settled $false
    CheckFits $line '00000014' 'head_to_stowed' $player.fit 3
    foreach ($repeat in 1..2) {
        $line = @(Get-Content -LiteralPath $log).Count
        Command 'cgf "SuitProtocolNative.ToggleHelmetHold"'
        $null = Motion ("$attempt-repeat-hold-$repeat") 700
        $null = Settled $false
        CheckFits $line '00000014' 'hold' $player.fit 3
        Record "repeat-hold-$repeat" $line
    }
    $result.outcome = 'passed-native-and-capture-pending-visual-review'
} catch { Set-SuitCheckFailure $_; throw } finally {
    Complete-SuitCheck -Cleanup {
        Command 'cgf "SuitProtocolNative.DebugReleaseCompanion" 22918'
        Command ('player.unequipitem ' + $playerHelmet)
        Command ('00005986.unequipitem ' + $companionHelmet)
        Command 'player.equipitem 001E2B17'
        Command '00005986.equipitem 00104632'
        Command '00005986.setrestrained 0'
        Command 'cgf "SuitProtocolNative.ForceReconciliation"'
    }
}
