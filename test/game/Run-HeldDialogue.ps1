#requires -Version 7.2
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'Harness.ps1')
Start-SuitCheck -Name 'held-dialogue' -SourcePath $PSCommandPath -RequireAutomatic
function Dump([string]$kind = 'Companion') { Get-Dump $Kind }
function State([string]$pattern) { Wait-Dump $pattern -Timeout 20 -Kind Companion }
function Player([string]$pattern) { Wait-Dump $pattern -Timeout 20 -Kind Protocol }
function Request([bool]$sealed) { Command ('cgf "SuitProtocolNative.DebugRequestCompanionState" 22918 ' + $sealed.ToString().ToLowerInvariant()) }
function Capture([string]$name) { $null = Save-Capture ($attempt + '-' + $name) }

function Dialogue([bool]$open) {
    if ($open) { Command '00005986.activate player' }
    else { Command 'cgf "Game.RequestDialogueExit"' }
    # The harness status lists selected menus only; DialogueMenu is omitted.
    # Read the production native availability check, not the command receipt.
    $null = Wait-Observed ('dialogue open=' + $open) { Dump 'Protocol' } {
        param($s) $s -match '\[ProtocolDump\] availability=\w+ blocker=(\w+)' -and (($Matches[1] -eq 'DIALOGUE') -eq $open)
    } 15
}
function Seal {
    Request $true
    $null = State 'phase=2 desired=1 scene=0 hold=0 .*dialogueHeld=false'
    Command '00005986.moveto player 1.5 2 0'
}
function Held {
    Request $false
    $sample = State 'phase=3 .*scene=[1-9][0-9]* .*holdingHelmet=true dialogueHeld=false'
    [int]([regex]::Match($sample, '\[Companion 00005986\].*scene=(\d+) ').Groups[1].Value)
}
try {
    Show-FixtureSuits
    Command 'cgf "SuitProtocolFollowerTest.FollowSarah"'
    $null = State 'phase=2 desired=1 scene=0 hold=0 .*automatic=true'
    $line = (Get-LogMark $log)
    Command 'coc QASmoke'
    $null = Wait-Cell 0x2BE3A9 -Timeout 30
    Command '00005986.moveto player 1.5 2 0'
    $sample = State 'phase=3 .*scene=[1-9][0-9]* .*holdingHelmet=true dialogueHeld=false'
    $scene = [int]([regex]::Match($sample, '\[Companion 00005986\].*scene=(\d+) ').Groups[1].Value)
    if ((Since $line) -notmatch 'OSF scene .*head_to_stowed.*actor=00005986') { throw 'Automatic arrival removal was not observed.' }
    Dialogue $true
    $null = State ("scene=$scene .*holdingHelmet=true dialogueHeld=true")
    Start-Sleep -Seconds 6
    $null = State ("scene=$scene .*holdingHelmet=true dialogueHeld=true")
    Capture 'automatic-arrival-held-in-dialogue'
    Dialogue $false
    $null = State 'phase=0 desired=0 scene=0 hold=0'
    Record 'automatic-arrival-keeps-held-helmet-through-dialogue'

    Seal
    $line = (Get-LogMark $log)
    $scene = Held
    Dialogue $true
    $null = State ("scene=$scene .*holdingHelmet=true dialogueHeld=true")
    Start-Sleep -Seconds 6
    $null = State ("scene=$scene .*holdingHelmet=true dialogueHeld=true")
    Capture 'sarah-held-in-dialogue'
    Dialogue $false
    $null = State 'phase=0 desired=0 scene=0 hold=0 .*dialogueHeld=false'
    $observed = Since $line
    $speed = '[SceneSpeed 00005986] scene=0x{0:x8} speed=' -f $scene
    $paused = $observed.IndexOf($speed + '0.000', [StringComparison]::Ordinal)
    $resumed = $observed.IndexOf($speed + '1.000', [StringComparison]::Ordinal)
    if ($paused -lt 0 -or $resumed -le $paused) { throw "Scene $scene did not pause and resume in order." }
    Capture 'sarah-stowed-after-dialogue'
    Record 'real-dialogue-preserves-held-scene-and-resumes'

    Seal
    Dialogue $true
    $line = (Get-LogMark $log)
    Request $false
    $null = Wait-Observed 'request refused during dialogue' { Since $line } { param($s) $s -match 'request rejected: actor busy' } 5
    Start-Sleep -Seconds 2
    $null = State 'phase=2 desired=1 scene=0 hold=0 .*dialogueHeld=false'
    Dialogue $false
    Record 'dialogue-does-not-start-new-removal'

    Command 'cgf "SuitProtocolNative.RequestState" true 1 true'
    $null = Player 'phase=SEALED stable=SEALED desired=SEALED visual=SEALED'
    Request $false
    Command 'cgf "SuitProtocolNative.RequestState" false 1'
    $null = State 'phase=3 .*holdingHelmet=true dialogueHeld=false'
    $null = Player 'active=true helmetHold=true .*dialogueHeld=false'
    Dialogue $true
    $null = State 'holdingHelmet=true dialogueHeld=true'
    $null = Player 'helmetHold=true .*dialogueHeld=true'
    Command 'cgf "SuitProtocolNative.DebugReleaseCompanion" 22918'
    $null = State 'no live session; saved binding 00000000'
    $null = Player 'helmetHold=true .*dialogueHeld=true'
    Capture 'player-held-after-companion-release'
    Dialogue $false
    $null = Player 'phase=UNSEALED stable=UNSEALED desired=UNSEALED visual=UNSEALED.*active=false helmetHold=false .*dialogueHeld=false'
    Record 'independent-player-hold-survives-companion-release'

    Command 'cgf "SuitProtocolFollowerTest.DismissSarah"'
    $null = State 'no live session; saved binding 00000000'
    $fixture = Read-JsonFile (Join-Path $script:FixtureRoot 'fixture.json')
    Assert-FixtureUnchanged $fixture
    $result.originalSaveAndSidecarsUnchanged = $true
    $result.outcome = 'passed-state-and-lifecycle'
} catch { Set-SuitCheckFailure $_; throw } finally {
    Complete-SuitCheck
}
