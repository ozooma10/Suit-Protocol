#requires -Version 7.2
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'Harness.ps1')
Start-SuitCheck -Name 'follower-regression' -SourcePath $PSCommandPath -RequireAutomatic
function Dump { Get-Dump Companion }
function State([string]$pattern) { Wait-Dump $pattern -Timeout 25 -Kind Companion }
function Fixture([string]$name) { Command ('cgf "SuitProtocolFollowerTest.' + $name + '"') }
function Capture([string]$name) { $null = Save-Capture ($attempt + '-' + $name) }

try {
    Show-FixtureSuits -IncludeAndreja
    Fixture 'FollowSarah'
    $null = State 'phase=2 desired=1 scene=0 hold=0 .*automatic=true'
    Capture 'automatic-exposed-enrollment'
    Record 'automatic-enrollment'

    $arrivalLine = (Get-LogMark $log)
    Command 'coc QASmoke'
    $null = Wait-Cell 0x2BE3A9 -Timeout 20 -AllowMenus
    Command '00005986.moveto player 1.5 2 0'
    $null = State 'phase=0 desired=0 scene=0 hold=0 .*automatic=true'
    Capture 'automatic-arrival-stowed'
    Record 'independent-breathable-arrival'
    $arrivalLog = Since $arrivalLine
    $gap = Get-SceneStartGap $arrivalLog 'head_to_stowed'
    $result.arrivalStartGapSeconds = $gap
    Record 'shared-arrival-stagger'

    Fixture 'WaitSarah'
    $null = State 'no live session; saved binding 00000000'
    Capture 'waiting-native-outfit'
    $waiting = Dump
    if ($waiting -notmatch '\[Follower\] state=2 actor=00005986 target=00000000') { throw 'Waiting was not observed through vanilla follower state.' }
    Record 'waiting-release'

    Fixture 'ResumeSarah'
    $null = State 'phase=0 desired=0 scene=0 hold=0 .*automatic=true'
    Capture 'resumed-stowed'
    # A following actor in the same breathable cell mirrors a real manual
    # override, including its reversal after re-enrollment.
    $null = Wait-PlayerSettled UNSEALED -NoPending
    Command 'cgf "SuitProtocolNative.ToggleManual"'
    $null = Wait-PlayerSettled SEALED -NoPending
    $null = State 'phase=2 desired=1 scene=0 hold=0 .*automatic=true'
    Command 'cgf "SuitProtocolNative.ToggleManual"'
    $null = Wait-PlayerSettled UNSEALED -NoPending
    $null = State 'phase=0 desired=0 scene=0 hold=0 .*automatic=true'
    Record 'resumed-follower-mirrors-safe-cell-overrides'

    $save = 'SPFollower' + [guid]::NewGuid().ToString('N')
    Save-PrivateGame $save
    $result.save = $save
    Fixture 'DismissSarah'
    $null = State 'no live session; saved binding 00000000'
    $line = (Get-LogMark $log)
    Command ('load ' + $save)
    $null = Wait-Observed 'automatic ownership restored' { Since $line } { param($s) $s -match '\[Companion 00005986\] bound automatic follower session' } 30
    $null = State 'phase=0 desired=0 scene=0 hold=0 .*automatic=true'
    Command '00005986.moveto player 1.5 2 0'
    Start-Sleep -Seconds 2
    Capture 'automatic-loaded-stowed'
    Record 'automatic-save-load'

    Fixture 'DismissSarah'
    $null = State 'no live session; saved binding 00000000'
    Start-Sleep -Seconds 2
    $dismissed = Dump
    if ($dismissed -notmatch '\[Follower\] state=0 actor=00000000 target=00000000') { throw 'Dismissal was not observed.' }
    Capture 'dismissed-native-outfit'
    Record 'dismissal-release'

    Fixture 'FollowSarah'
    $null = State 'phase=0 desired=0 scene=0 hold=0 .*automatic=true'
    Command 'cgf "SuitProtocolNative.DebugReleaseCompanion" 22918'
    $null = State 'no live session; saved binding 00000000'
    Start-Sleep -Seconds 2
    $released = Dump
    if ($released -notmatch 'suppressed=00005986' -or $released -notmatch 'no live session') { throw 'Explicit release immediately re-enrolled the actor.' }
    Fixture 'DismissSarah'
    $null = State '\[Follower\] state=0 actor=00000000 target=00000000'
    Record 'explicit-release-respected'

    Fixture 'FollowSarah'
    $null = State '\[Companion 00005986\] phase=0 desired=0 scene=0 hold=0 .*automatic=true'
    Fixture 'AddPartyFollower'
    $andreja = '\[Companion 000059A9\] phase=0 desired=0 scene=0 hold=0 .*automatic=true'
    $sarah = '\[Companion 00005986\] phase=0 desired=0 scene=0 hold=0 .*automatic=true'
    $party = State $andreja
    if ($party -notmatch $sarah) { throw 'Adding Andreja displaced Sarah.' }
    $save = 'SPFollowerParty' + [guid]::NewGuid().ToString('N')
    Save-PrivateGame $save
    Fixture 'WaitSarah'
    $null = State '\[Follower\] state=2 actor=00005986'
    $null = Wait-Observed 'only Sarah released' { Dump } {
        param($s) $s -match $andreja -and $s -notmatch '\[Companion 00005986\] phase='
    } 25
    $line = Get-LogMark $log
    Command ('load ' + $save)
    $null = Wait-Observed 'both party sessions restored' { Since $line } {
        param($s) $s -match '\[Companion 00005986\] bound automatic' -and $s -match '\[Companion 000059A9\] bound automatic'
    } 30
    $null = Wait-Observed 'both party members settled' { Dump } { param($s) $s -match $sarah -and $s -match $andreja } 25
    Fixture 'RemovePartyFollower'
    $null = Wait-Observed 'Sarah still active after Andreja dismissed' { Dump } {
        param($s) $s -match $sarah -and $s -notmatch '\[Companion 000059A9\] phase='
    } 25
    Fixture 'DismissSarah'
    $null = State 'no live session; saved binding 00000000'
    Record 'two-active-followers-wait-save-load-and-dismissal'

    $fixture = Read-JsonFile (Join-Path $script:FixtureRoot 'fixture.json')
    Assert-FixtureUnchanged $fixture
    $result.originalSaveAndSidecarsUnchanged = $true
    $result.outcome = 'passed-state-and-lifecycle'
} catch { Set-SuitCheckFailure $_; throw } finally {
    Complete-SuitCheck
}
