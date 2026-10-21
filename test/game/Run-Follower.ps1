#requires -Version 7.2
$ErrorActionPreference = 'Stop'
$repo = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../..'))
$null = . (Join-Path $repo 'tools/Test-Companion.ps1') -Action Status
if (-not $script:Run.automaticCompanion) { throw 'Start the companion fixture with -Automatic first.' }
$lock = [IO.File]::Open((Join-Path $script:HarnessRoot 'state/runner.lock'), 'OpenOrCreate', 'ReadWrite', 'None')
$log = Join-Path $script:Run.logs 'Suit Protocol.log'
$startLine = @(Get-Content -LiteralPath $log).Count
$attempt = Get-Date -Format 'HHmmss'
$result = @{outcome='running'; visualReview='pending'; checks=@(); sourceRevision=(git -C $repo rev-parse HEAD)}
function Command([string]$text) { $null = Invoke-ConsoleCommand $text }
function Since([int]$line) { @(Get-Content -LiteralPath $log | Select-Object -Skip $line) -join "`n" }
function Dump {
    $line = @(Get-Content -LiteralPath $log).Count
    Command 'cgf "SuitProtocolNative.DebugDumpCompanion"'
    Wait-Observed 'fresh companion dump' { Since $line } { param($s) $s -match '\[Presentation [0-9A-F]{8}\]|no live session' } 4
}
function State([string]$pattern) { Wait-Observed $pattern { Dump } { param($s) $s -match $pattern } 25 }
function Fixture([string]$name) { Command ('cgf "SuitProtocolFollowerTest.' + $name + '"') }
function Capture([string]$name) { $null = Save-Capture ($attempt + '-' + $name) }
function Record([string]$name) { $result.checks += $name; Write-Host "PASS: $name" }
try {
    Copy-Item -LiteralPath $PSCommandPath -Destination $script:Run.path
    $result.session = Get-GameState
    $settingsLog = Join-Path $script:Run.logs 'OSF Settings.log'
    if (-not ((Get-Content -LiteralPath $settingsLog -Raw) -match [regex]::Escape($script:Run.settingsValues))) { throw 'Settings did not confirm the private values directory.' }
    Fixture 'FollowSarah'
    $null = State 'phase=2 desired=1 scene=0 hold=0 .*automatic=true'
    Capture 'automatic-exposed-enrollment'
    Record 'automatic-enrollment'

    $arrivalLine = @(Get-Content -LiteralPath $log).Count
    Command 'coc QASmoke'
    $null = Wait-Observed 'QASmoke loaded' { Get-GameState } { param($s) $s.loaded -and -not $s.snapshotStale -and $s.cellFormId -eq 0x2BE3A9 } 20
    Command '00005986.moveto player 1.5 2 0'
    $null = State 'phase=0 desired=0 scene=0 hold=0 .*automatic=true'
    Capture 'automatic-arrival-stowed'
    Record 'independent-breathable-arrival'
    $arrivalLog = Since $arrivalLine
    $starts = [regex]::Matches($arrivalLog, '(?m)^\[(\d\d:\d\d:\d\d\.\d\d\d)\].*OSF scene .*head_to_stowed.* -> handle 0x(?!00000000)[0-9a-f]+ actor=(00000014|00005986)')
    $playerStart = @($starts | Where-Object { $_.Groups[2].Value -eq '00000014' })[0]
    $companionStart = @($starts | Where-Object { $_.Groups[2].Value -eq '00005986' })[0]
    if (-not $playerStart -or -not $companionStart) { throw 'Both automatic arrival scene starts were not observed.' }
    $gap = ([TimeSpan]::Parse($companionStart.Groups[1].Value) - [TimeSpan]::Parse($playerStart.Groups[1].Value)).TotalSeconds
    if ($gap -lt 0) { $gap += 86400 }
    if ($gap -lt 1.99 -or $gap -gt 3.5) { throw "Unexpected automatic arrival start gap: $gap seconds." }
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
    Command 'cgf "SuitProtocolNative.SetEnvironmentState" 2'
    Start-Sleep -Seconds 1
    $null = State 'phase=0 desired=0 scene=0 hold=0 .*automatic=true'
    Command 'cgf "SuitProtocolNative.SetEnvironmentState" 0'
    Record 'resume-and-player-environment-isolation'

    $save = 'SPFollower' + [guid]::NewGuid().ToString('N')
    Command ('save ' + $save)
    $null = Wait-Observed 'private automatic save and sidecar' { @(Get-ChildItem -LiteralPath $script:SaveRoot -Filter ($save + '.*') | Select-Object Name, Extension, Length) } { param($files) @($files | Where-Object Extension -eq '.sfs').Count -eq 1 -and @($files | Where-Object Extension -eq '.osf').Count -eq 1 } 15
    $result.save = $save
    Fixture 'DismissSarah'
    $null = State 'no live session; saved binding 00000000'
    $line = @(Get-Content -LiteralPath $log).Count
    Command ('load ' + $save)
    $null = Wait-Observed 'automatic ownership restored' { Since $line } { param($s) $s -match 'restored automatic follower session' } 30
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
    $line = @(Get-Content -LiteralPath $log).Count
    Fixture 'FollowAndreja'
    $null = State '\[Companion 000059A9\] phase=0 desired=0 scene=0 hold=0 .*automatic=true'
    $switchLog = Since $line
    $releasedAt = $switchLog.IndexOf('[Companion 00005986] released;')
    $boundAt = $switchLog.IndexOf('[Companion 000059A9] bound automatic follower session')
    if ($releasedAt -lt 0 -or $boundAt -le $releasedAt) { throw 'Replacement bound before prior presentation ownership was released.' }
    Command '000059A9.moveto player 1.5 2 0'
    Start-Sleep -Seconds 2
    Capture 'replacement-andreja-stowed'
    Fixture 'DismissAndreja'
    $null = State 'no live session; saved binding 00000000'
    Record 'follower-replacement-after-cleanup'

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
    Since $startLine | Set-Content -LiteralPath (Join-Path $script:Run.path 'follower-regression.log')
    Write-JsonFile (Join-Path $script:Run.path 'follower-regression.json') $result
    $lock.Dispose()
}
