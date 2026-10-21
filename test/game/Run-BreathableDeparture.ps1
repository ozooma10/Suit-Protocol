#requires -Version 7.2
$ErrorActionPreference = 'Stop'
$repo = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../..'))
$null = . (Join-Path $repo 'tools/Test-Companion.ps1') -Action Status
if (-not $script:Run.automaticCompanion) { throw 'Start a private fixture with -Automatic first.' }
$lock = [IO.File]::Open((Join-Path $script:HarnessRoot 'state/runner.lock'), 'OpenOrCreate', 'ReadWrite', 'None')
$log = Join-Path $script:Run.logs 'Suit Protocol.log'
$startLine = @(Get-Content -LiteralPath $log).Count
$attempt = Get-Date -Format 'HHmmss'
$result = @{outcome='running'; visualReview='pending'; checks=@(); sourceRevision=(git -C $repo rev-parse HEAD)}
function Command([string]$text) { $null = Invoke-ConsoleCommand $text }
function Since([int]$line) { @(Get-Content -LiteralPath $log | Select-Object -Skip $line) -join "`n" }
function Dump {
    $line = @(Get-Content -LiteralPath $log).Count
    Command 'cgf "SuitProtocolNative.DebugDumpProtocol"'
    Wait-Observed 'fresh protocol dump' { Since $line } { param($s) $s -match '\[EnvironmentProbe\] ship inSpace=' } 4
}
try {
    Copy-Item -LiteralPath $PSCommandPath -Destination $script:Run.path
    $result.session = Get-GameState
    $settingsLog = Join-Path $script:Run.logs 'OSF Settings.log'
    if (-not ((Get-Content -LiteralPath $settingsLog -Raw) -match [regex]::Escape($script:Run.settingsValues))) { throw 'Private Settings isolation not confirmed.' }
    Command 'cgf "SuitProtocolFollowerTest.FollowSarah"'
    Command 'coc CityNewAtlantisLodgeInt'
    $null = Wait-Observed 'Lodge loaded' { Get-GameState } {
        param($s) $s.loaded -and -not $s.snapshotStale -and $s.cellFormId -eq 0x6BB29 -and $s.menus.Count -eq 0
    } 35
    # Static door-pair placement from Starfield.esm, in native metres.
    Command 'player.moveto 0006BB50'
    Command 'player.setpos x 10.1'
    Command 'player.setpos y -85.2024'
    Command 'player.setpos z 0.0603'
    Command 'player.setangle x 0'
    Command 'player.setangle z 90'
    Command 'cgf "Game.ForceFirstPerson"'
    Command '00005986.moveto player 3 3 0'
    Command '0006BB50.unlock'
    Command ('cgf "SuitProtocolDepartureTest.Position" 5.0 ' + 0x6BB50)
    Start-Sleep -Milliseconds 1200
    Command 'player.setangle z 270'
    Command ('cgf "SuitProtocolDepartureTest.Approach" ' + 0x6BB50)
    $null = Wait-Observed 'confirmed breathable Lodge exit' { Since $startLine } {
        param($s) $s -match '\[Departure\] door=0006BB50 .*destinationDoor=0005C480 .*environment=BREATHABLE'
    } 15
    $null = Wait-Observed 'unsealed at breathable exit' { Dump } {
        param($s) $s -match 'state phase=UNSEALED stable=UNSEALED desired=UNSEALED .*active=false' -and
            $s -match '\[DepartureDump\] nearby=0006BB50 .*armed=true active=false'
    } 25
    Start-Sleep -Seconds 3
    $sample = Dump
    if ($sample -notmatch '\[DepartureDump\] nearby=0006BB50 .*armed=true active=false') { throw 'Breathable exit did not remain nearby, armed and inactive.' }
    Command 'cgf "SuitProtocolNative.DebugDumpCompanion"'
    $null = Wait-Observed 'Sarah unsealed at breathable exit' { Since $startLine } {
        param($s) $s -match '\[Companion 00005986\] phase=0 desired=0 scene=0 hold=0 loaded=true .*automatic=true'
    } 15
    if ((Since $startLine) -match '\[Departure\].*anticipation started') { throw 'Breathable exit incorrectly started anticipation.' }
    $null = Save-Capture ($attempt + '-breathable-exit')
    $result.checks += 'confirmed-breathable-exterior-does-not-seal-either-actor'
    $result.outcome = 'passed'
    Write-Host 'PASS: confirmed-breathable-exterior-does-not-seal-either-actor'
} catch {
    $result.outcome = 'failed'; $result.error = $_.Exception.Message
    throw
} finally {
    $result.finishedAt = (Get-Date).ToUniversalTime().ToString('o')
    Write-JsonFile (Join-Path $script:Run.path ($attempt + '-breathable-departure.json')) $result
    Since $startLine | Set-Content (Join-Path $script:Run.path ($attempt + '-breathable-departure.log'))
    $lock.Dispose()
}
