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
function Dump {
    $line = @(Get-Content -LiteralPath $log).Count
    Command 'cgf "SuitProtocolNative.DebugDumpCompanion"'
    Wait-Observed 'fresh companion dump' { Since $line } { param($s) $s -match '\[Presentation [0-9A-F]{8}\]|no live session' } 4
}
function State([string]$pattern) { Wait-Observed $pattern { Dump } { param($s) $s -match $pattern } 25 }
function Fixture([string]$name) { Command ('cgf "SuitProtocolFollowerTest.' + $name + '"') }
function Capture([string]$name) { $null = Save-Capture ($attempt + '-' + $name) }
function Record([string]$name) { $result.checks += $name; Write-Host "PASS: $name" }
function Cell([uint32]$id) {
    $null = Wait-Observed ('loaded cell {0:X8}' -f $id) { Get-GameState } {
        param($s) $s.loaded -and -not $s.snapshotStale -and $s.cellFormId -eq $id -and $s.menus.Count -eq 0
    } 35
}
function Setting([string]$kind, [string]$key, [string]$value) {
    Command ('cgf "OSFSettings.Set' + $kind + '" "osf.suit-protocol" "' + $key + '" ' + $value)
    $null = Wait-Observed ('private setting ' + $key + '=' + $value) {
        Read-JsonFile (Join-Path $script:Run.settingsValues 'osf.suit-protocol.json')
    } { param($s) [string]$s.values[$key] -ieq $value.Trim('"') } 5
}
function SarahIdle([int]$phase, [string]$cell = '[0-9A-F]{8}') {
    $desired = if ($phase -eq 2) {1} else {0}
    $null = State ("\[Companion 00005986\] phase=$phase desired=$desired scene=0 hold=0 loaded=true .*releasing=false automatic=true cell=$cell")
}
function BeginRemoval {
    Command 'cgf "SuitProtocolNative.DebugRequestCompanionState" 22918 true'
    SarahIdle 2
    Command 'cgf "SuitProtocolNative.DebugRequestCompanionState" 22918 false'
    $null = State '\[Companion 00005986\] phase=3 desired=0 scene=[1-9][0-9]* hold=0 loaded=true'
}
try {
    Copy-Item -LiteralPath $PSCommandPath -Destination $script:Run.path
    $result.session = Get-GameState
    $settingsLog = Join-Path $script:Run.logs 'OSF Settings.log'
    if (-not ((Get-Content -LiteralPath $settingsLog -Raw) -match [regex]::Escape($script:Run.settingsValues))) { throw 'Live Settings isolation was not confirmed.' }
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
    $line = @(Get-Content -LiteralPath $log).Count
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
    $exitLine = @(Get-Content -LiteralPath $log).Count
    Command '002B3BC7.activate player'
    Cell 0x2C7792
    Command '00005986.moveto player 1.5 2 0'
    SarahIdle 2 '002C7792'
    $exitLog = Since $exitLine
    if ($exitLog -notmatch 'OSF scene .*stowed_to_head.*actor=00005986' -or
        $exitLog -match '\[Companion 00005986\] (released|bound)') { throw 'Door exit skipped motion by releasing/rebinding the companion.' }
    Capture 'outdoors-sealed'
    Record 'actual-door-exit-seals-companion'

    $arrivalLine = @(Get-Content -LiteralPath $log).Count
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
    Since $startLine | Set-Content -LiteralPath (Join-Path $script:Run.path ($attempt + '-companion-lifecycle.log'))
    Write-JsonFile (Join-Path $script:Run.path ($attempt + '-companion-lifecycle.json')) $result
    $lock.Dispose()
}
