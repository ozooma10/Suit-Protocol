#requires -Version 7.2
$ErrorActionPreference = 'Stop'
$repo = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../..'))
$null = . (Join-Path $repo 'tools/Test-Companion.ps1') -Action Status
if (-not $script:Run.automaticCompanion) { throw 'Start a fresh companion fixture with -Automatic first.' }
$lock = [IO.File]::Open((Join-Path $script:HarnessRoot 'state/runner.lock'), 'OpenOrCreate', 'ReadWrite', 'None')
$log = Join-Path $script:Run.logs 'Suit Protocol.log'
$startLine = @(Get-Content -LiteralPath $log).Count
$attempt = Get-Date -Format 'HHmmss'
$result = @{outcome='running'; visualReview='pending'; checks=@(); sourceRevision=(git -C $repo rev-parse HEAD)}
function Command([string]$text) { $null = Invoke-ConsoleCommand $text }
function Since([int]$line) { @(Get-Content -LiteralPath $log | Select-Object -Skip $line) -join "`n" }
function Dump([string]$kind = 'Companion') {
    $line = @(Get-Content -LiteralPath $log).Count
    Command ('cgf "SuitProtocolNative.DebugDump' + $kind + '"')
    $end = if ($kind -eq 'Companion') { '\[Presentation 00005986\]|no live session' } else { '\[EnvironmentProbe\] ship inSpace=' }
    Wait-Observed ($kind + ' dump') { Since $line } { param($s) $s -match $end } 4
}
function State([string]$pattern) { Wait-Observed $pattern { Dump } { param($s) $s -match $pattern } 20 }
function Player([string]$pattern) { Wait-Observed $pattern { Dump 'Protocol' } { param($s) $s -match $pattern } 20 }
function Request([bool]$sealed) { Command ('cgf "SuitProtocolNative.DebugRequestCompanionState" 22918 ' + $sealed.ToString().ToLowerInvariant()) }
function Capture([string]$name) { $null = Save-Capture ($attempt + '-' + $name) }
function Record([string]$name) { $result.checks += $name; Write-Host "PASS: $name" }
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
    Copy-Item -LiteralPath $PSCommandPath -Destination $script:Run.path
    $result.session = Get-GameState
    $settingsLog = Join-Path $script:Run.logs 'OSF Settings.log'
    if (-not ((Get-Content -LiteralPath $settingsLog -Raw) -match [regex]::Escape($script:Run.settingsValues))) { throw 'Live Settings isolation was not confirmed.' }
    Command 'cgf "SuitProtocolFollowerTest.FollowSarah"'
    $null = State 'phase=2 desired=1 scene=0 hold=0 .*automatic=true'
    $line = @(Get-Content -LiteralPath $log).Count
    Command 'coc QASmoke'
    $null = Wait-Observed 'QASmoke loaded' { Get-GameState } { param($s) $s.loaded -and -not $s.snapshotStale -and $s.cellFormId -eq 0x2BE3A9 -and $s.menus.Count -eq 0 } 30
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
    $line = @(Get-Content -LiteralPath $log).Count
    $scene = Held
    Dialogue $true
    $null = State ("scene=$scene .*holdingHelmet=true dialogueHeld=true")
    Start-Sleep -Seconds 6
    $null = State ("scene=$scene .*holdingHelmet=true dialogueHeld=true")
    Capture 'sarah-held-in-dialogue'
    Dialogue $false
    $null = State 'phase=0 desired=0 scene=0 hold=0 .*dialogueHeld=false'
    $observed = Since $line
    if ($observed -notmatch "\[DialogueHold 00005986\] scene=$scene speed=0.000" -or
        $observed -notmatch "\[DialogueHold 00005986\] scene=$scene speed=1.000") { throw 'The owned scene pause/resume was not observed.' }
    Capture 'sarah-stowed-after-dialogue'
    Record 'real-dialogue-preserves-held-scene-and-resumes'

    Seal
    Dialogue $true
    $line = @(Get-Content -LiteralPath $log).Count
    Request $false
    $null = Wait-Observed 'request refused during dialogue' { Since $line } { param($s) $s -match 'request rejected: actor busy' } 5
    Start-Sleep -Seconds 2
    $null = State 'phase=2 desired=1 scene=0 hold=0 .*dialogueHeld=false'
    Dialogue $false
    Record 'dialogue-does-not-start-new-removal'

    Command 'cgf "SuitProtocolNative.RequestState" true 1 50 2'
    $null = Player 'phase=SEALED stable=SEALED desired=SEALED visual=SEALED'
    Request $false
    Command 'cgf "SuitProtocolNative.RequestState" false 1 50 0'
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
    foreach ($file in $fixture.files) {
        if ((Get-FileHash -LiteralPath (Join-Path (Split-Path $fixture.sourceSave -Parent) $file.name)).Hash -ne $file.sha256) { throw 'Original save or sidecar changed.' }
    }
    $result.originalSaveAndSidecarsUnchanged = $true
    $result.outcome = 'passed-state-and-lifecycle'
} catch {
    $result.outcome = 'failed'
    $result.error = $_.ToString()
    throw
} finally {
    Since $startLine | Set-Content -LiteralPath (Join-Path $script:Run.path ($attempt + '-held-dialogue.log'))
    Write-JsonFile (Join-Path $script:Run.path ($attempt + '-held-dialogue.json')) $result
    $lock.Dispose()
}
