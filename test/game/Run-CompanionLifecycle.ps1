#requires -Version 7.2
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'Harness.ps1')
Start-SuitCheck -Name 'companion-lifecycle' -SourcePath $PSCommandPath -RequireAutomatic
function Dump { Get-Dump Companion }
function State([string]$pattern) { Wait-Dump $pattern -Timeout 25 -Kind Companion }
function Fixture([string]$name) { Command ('cgf "SuitProtocolFollowerTest.' + $name + '"') }
function Capture([string]$name) { $null = Save-Capture ($attempt + '-' + $name) }

function Cell([uint32]$id) { $null = Wait-Cell $id }
function Setting([string]$kind, [string]$key, [string]$value) {
    Command ('cgf "OSFSettings.Set' + $kind + '" "osf.suit-protocol" "' + $key + '" ' + $value)
    $null = Wait-Observed ('private setting ' + $key + '=' + $value) {
        Read-JsonFile (Join-Path $script:Run.settingsValues 'osf.suit-protocol.json')
    } { param($s) [string]$s.values[$key] -ieq $value.Trim('"') } 5
}
function SarahIdle([int]$phase, [string]$cell = '[0-9A-F]{8}') {
    $null = Wait-CompanionSettled $phase -Timeout 25 -Extra (" .*releasing=false automatic=true cell=$cell")
}
function BeginRemoval {
    Command 'cgf "SuitProtocolNative.DebugRequestCompanionState" 22918 true'
    SarahIdle 2
    Command 'cgf "SuitProtocolNative.DebugRequestCompanionState" 22918 false'
    $null = State '\[Companion 00005986\] phase=3 desired=0 scene=[1-9][0-9]* hold=0 loaded=true'
}
try {
    Fixture 'FollowSarah'
    SarahIdle 2
    Command 'coc QASmoke'
    Cell 0x2BE3A9
    Command '00005986.moveto player 1.5 2 0'
    SarahIdle 0 '002BE3A9'

    Command '00005986.moveto 002B3BC7'
    $null = State '\[Companion 00005986\].*scene=0 hold=0 loaded=false .*reconcile=true releasing=false'
    Command '00005986.moveto player 1.5 2 0'
    SarahIdle 0 '002BE3A9'
    Command '00005986.moveto player 1.5 2 0'
    Start-Sleep -Seconds 2
    Capture 'unloaded-return'
    Record '3d-unload-and-return'

    Command '00005986.moveto 002B3BC7'
    $null = State '\[Companion 00005986\].*loaded=false'
    Fixture 'DismissSarah'
    $null = State '\[Companion 00005986\].*loaded=false .*releasing=true'
    $line = (Get-LogMark $log)
    Fixture 'FollowAndreja'
    $null = State '\[Follower\] state=1 actor=000059A9 target=000059A9'
    $pending = Dump
    if ($pending -notmatch '\[Companion 00005986\].*loaded=false .*releasing=true' -or (Since $line) -match '\[Companion 000059A9\] bound') { throw 'Unloaded ownership was abandoned before cleanup.' }
    Command '00005986.moveto player 1.5 2 0'
    $null = State '\[Companion 000059A9\] phase=0 desired=0 scene=0 hold=0 loaded=true'
    $switched = Since $line
    if ($switched.IndexOf('[Companion 00005986] released;') -lt 0 -or
        $switched.IndexOf('[Companion 000059A9] bound') -le $switched.IndexOf('[Companion 00005986] released;')) { throw 'Replacement did not wait for unloaded cleanup.' }
    Fixture 'DismissAndreja'
    $null = State 'no live session; saved binding 00000000'
    Record 'dismissed-unloaded-actor-retains-slot-until-cleanup'

    Fixture 'FollowSarah'
    SarahIdle 0
    BeginRemoval
    Setting 'Bool' 'companion.enabled' 'false'
    $null = State 'no live session; saved binding 00000000'
    Start-Sleep -Seconds 2
    $null = State 'no live session; saved binding 00000000'
    Capture 'disabled-during-removal'
    Setting 'Bool' 'companion.enabled' 'true'
    SarahIdle 0
    Record 'disable-during-motion-and-reenable'

    BeginRemoval
    Setting 'Enum' 'mode' '"manual"'
    $null = State 'no live session; saved binding 00000000'
    Start-Sleep -Seconds 2
    $null = State 'no live session; saved binding 00000000'
    Setting 'Enum' 'mode' '"follow_game"'
    SarahIdle 0
    Capture 'automatic-after-manual-switch'
    Record 'manual-mode-during-motion-and-return'

    Command '00005986.moveto 002B3BC7'
    $null = State '\[Companion 00005986\].*loaded=false'
    Setting 'Bool' 'companion.enabled' 'false'
    $null = State '\[Companion 00005986\].*loaded=false .*releasing=true'
    Setting 'Bool' 'companion.enabled' 'true'
    $null = State '\[Follower\] state=1 actor=00005986 target=00005986'
    Command '00005986.moveto player 1.5 2 0'
    SarahIdle 0
    Record 'reenable-while-unloaded-finishes-cleanup-and-reenrolls'

    Command 'coc CityCydoniaMainLevel'
    Cell 0x2B3DA2
    Command '00005986.moveto player 1.5 2 0'
    SarahIdle 0 '002B3DA2'
    $exitLine = (Get-LogMark $log)
    Command '002B3BC7.activate player'
    Cell 0x2C7792
    Command '00005986.moveto player 1.5 2 0'
    SarahIdle 2 '002C7792'
    $exitLog = Since $exitLine
    if ($exitLog -notmatch 'OSF scene .*stowed_to_head.*actor=00005986' -or
        $exitLog -match '\[Companion 00005986\] (released|bound)') { throw 'Door exit skipped motion by releasing/rebinding the companion.' }
    Capture 'outdoors-sealed'
    Record 'actual-door-exit-seals-companion'

    $arrivalLine = (Get-LogMark $log)
    Command '002DC7E0.activate player'
    Cell 0x2B3DA2
    Command '00005986.moveto player 1.5 2 0'
    $null = State '\[Companion 00005986\] phase=3 desired=0 scene=[1-9][0-9]*.*cell=002B3DA2'
    if ((Since $arrivalLine) -match '\[Companion 00005986\] (released|bound)') { throw 'Arrival replaced the original companion session.' }
    # Reverse while removal is active; the destination must win even if an old
    # animation end/cue arrives later. Keep real environment decisions intact.
    Command '002B3BC7.activate player'
    Cell 0x2C7792
    Command '00005986.moveto player 1.5 2 0'
    SarahIdle 2 '002C7792'
    Start-Sleep -Seconds 6
    SarahIdle 2 '002C7792'
    Capture 'outdoor-interrupted-removal'
    Record 'door-reversal-during-removal-rejects-late-unseal'

    Command '002DC7E0.activate player'
    Cell 0x2B3DA2
    Command '00005986.moveto player 1.5 2 0'
    SarahIdle 0 '002B3DA2'
    Capture 'final-indoor-return'
    Record 'indoor-return-after-interruption'
    Fixture 'DismissSarah'
    $null = State 'no live session; saved binding 00000000'

    $fixture = Read-JsonFile (Join-Path $script:FixtureRoot 'fixture.json')
    Assert-FixtureUnchanged $fixture
    $result.originalSaveAndSidecarsUnchanged = $true
    $result.outcome = 'passed-state-and-lifecycle'
} catch { Set-SuitCheckFailure $_; throw } finally {
    Complete-SuitCheck
}
