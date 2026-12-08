#requires -Version 7.2
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
# This suite owns its simulated measurement windows.
$env:SUIT_PROFILE_WINDOW = $null
. (Join-Path $PSScriptRoot 'game/Harness.ps1') -DefinitionsOnly

# The imported native harness owns Session and replaces it with a handshake map.
# Dot-sourced fixture parameters must not constrain that shared variable.
$script:Session = $null
$script:Session = @{sessionId='offline-handshake'}

# Offline lifecycle tests: no fixture import, game process, or console command.
$testRoot = Join-Path $repo ('build/harness-tests/' + [guid]::NewGuid().ToString('N'))
$null = New-Item -ItemType Directory -Path $testRoot, (Join-Path $testRoot 'state')
$script:HarnessRoot = $testRoot
$script:GameDocuments = $testRoot
$script:Run = @{logs=$testRoot; path=$testRoot}
$testLog = Join-Path $testRoot 'Suit Protocol.log'
Set-Content -LiteralPath $testLog -Value @('old', 'baseline')
$script:commands = @()
$script:failReport = $false
function Assert($Passed, [string]$Message) { if (-not $Passed) { throw $Message } }
function Write-JsonFile($Path, $Value) {
    if ($script:failReport) { throw 'injected report failure' }
    $Value | ConvertTo-Json -Depth 12 | Set-Content -LiteralPath $Path
}
function Add-Evidence($Category, $Outcome, $Value) { $script:lastEvidence = $Outcome }
function Invoke-ConsoleCommand($Text) { $script:commands += $Text }
function Assert-Unlocked {
    $lease = [IO.File]::Open((Join-Path $testRoot 'state/runner.lock'), 'OpenOrCreate', 'ReadWrite', 'None')
    $lease.Dispose()
}

Start-SuitCheck 'success'
$locked = $false
try { Assert-Unlocked } catch { $locked = $true }
Assert $locked 'The check must hold the exclusive runner lease.'
Command @('first', 'second')
Assert (($script:commands -join ',') -eq 'first,second') 'Commands lost their order.'
Add-Content -LiteralPath $testLog -Value @('third', 'fourth')
Assert ((Since 2) -eq "third`nfourth") 'Default log tail mismatch.'
Assert (@(Since 3 -File $testLog -Lines).Count -eq 1) 'Single-line tail mismatch.'
Assert (@(Since 4 -Lines).Count -eq 0) 'Empty tail mismatch.'
Record 'recorded'
Complete-SuitCheck
Assert ($script:SuitCheck.Result.outcome -eq 'passed') 'Successful check was not recorded.'
Assert ($script:lastEvidence -eq 'passed') 'Evidence outcome missing.'
Assert-Unlocked

Start-SuitCheck 'failure'
try { throw 'scenario failed' } catch { Set-SuitCheckFailure $_ }
Complete-SuitCheck
Assert ($script:SuitCheck.Result.outcome -eq 'failed') 'Scenario failure was lost.'
Assert-Unlocked

Start-SuitCheck 'cleanup-failure'
$caught = $false
try { Complete-SuitCheck -Cleanup { throw 'cleanup failed' } } catch { $caught = $true }
Assert $caught 'Cleanup failure was swallowed.'
$report = Get-Content -LiteralPath ($script:SuitCheck.Path + '.json') -Raw | ConvertFrom-Json
Assert ($report.outcome -eq 'failed') 'Cleanup failure was not saved.'
Assert-Unlocked

Start-SuitCheck 'report-failure'
$script:failReport = $true
$caught = $false
try { Complete-SuitCheck } catch { $caught = $true }
Assert $caught 'Report failure was swallowed.'
Assert-Unlocked

$script:failReport = $false
Assert ((Get-LogMark $testLog) -eq 4) 'Log mark must use the full line count.'
Assert (@(Since 20 -File $testLog -Lines).Count -eq 0) 'A truncated log must not return old lines.'
$emptyLog = Join-Path $testRoot 'empty.log'
[IO.File]::WriteAllText($emptyLog, '')
Assert ((Since 0 -File $emptyLog) -eq '') 'Empty log must return empty text.'
Assert (-not (Test-DumpComplete '[AirlockDump] chamber=00000000' Protocol)) 'Penultimate protocol line accepted.'
Assert (-not (Test-DumpComplete '[Follower] state=0' Companion)) 'First companion line accepted as completion.'
Assert (-not (Test-DumpComplete '[ProtocolDump] availability=AVAILABLE' Both)) 'Both dump requires companion completion.'
Assert (Test-DumpComplete "[ProtocolDump] availability=AVAILABLE`n[CompanionDump] end" Both) 'Complete dump was rejected.'
Assert ((ConvertTo-PapyrusInt ([uint32]::MaxValue)) -eq -1) 'Papyrus form conversion must preserve all bits.'
Assert ((ConvertTo-PapyrusInt 0x5986) -eq 0x5986) 'Low form ID changed.'
$settled = 'phase=SEALED stable=SEALED desired=SEALED visual=SEALED override=NONE active=false helmetHold=false'
Assert (Test-PlayerSettled $settled SEALED) 'Stable state was rejected.'
Assert (-not (Test-PlayerSettled $settled SEALED -NoPending)) 'Missing pending state accepted.'
Assert (Test-PlayerSettled ($settled + "`n[ProtocolDump] pending=NONE") SEALED -NoPending) 'Settled no-pending state was rejected.'
Assert (-not (Test-PlayerSettled ($settled.Replace('active=false','active=true')) SEALED)) 'Active motion was accepted as settled.'
$events = "[23:59:59.500] OSF scene head_to_stowed -> handle 0x1 actor=00000014`n[00:00:01.500] OSF scene head_to_stowed -> handle 0x2 actor=00005986"
Assert ((Get-SceneStartGap $events head_to_stowed) -eq 2) 'Scene gap must cross midnight correctly.'

function Wait-Observed($Label, [scriptblock]$Read, [scriptblock]$Accept, $Timeout) {
    $value = & $Read
    if (& $Accept $value) { return $value }
    if ($script:finishObservation) { & $script:finishObservation }
    $value = & $Read
    if (& $Accept $value) { return $value }
    throw "Incomplete offline observation: $Label"
}
Start-SuitCheck 'polling'
$script:finishObservation = { Add-Content $testLog @('[ProtocolDump] availability=AVAILABLE', '[CompanionDump] end') }
$dump = Get-Dump Both
Assert (Test-DumpComplete $dump Both) 'Fresh dump did not wait for both completions.'
Assert (($script:commands[-2..-1] -join ',') -eq 'cgf "SuitProtocolNative.DebugDumpProtocol",cgf "SuitProtocolNative.DebugDumpCompanion"') 'Dump commands lost order.'
$script:SaveRoot = $testRoot
[IO.File]::WriteAllText((Join-Path $testRoot 'offline.sfs'), '')
[IO.File]::WriteAllText((Join-Path $testRoot 'offline.osf'), '')
$script:finishObservation = {
    [IO.File]::WriteAllText((Join-Path $testRoot 'offline.sfs'), 'save')
    [IO.File]::WriteAllText((Join-Path $testRoot 'offline.osf'), 'sidecar')
}
Save-PrivateGame offline
Assert ((Get-Item (Join-Path $testRoot 'offline.osf')).Length -gt 0) 'Empty sidecar was accepted.'
# Retrying the same save name must observe both new writes before accepting.
$script:finishObservation = { [IO.File]::AppendAllText((Join-Path $testRoot 'offline.sfs'), 'updated') }
$caught = $false
try { Save-PrivateGame offline } catch { $caught = $true }
Assert $caught 'Stale nonempty sidecar from the previous save was accepted.'
Complete-SuitCheck
Assert-Unlocked

$env:SUIT_PROFILE_WINDOW = 'transition'
$env:SUIT_PROFILE_BUDGETS = Join-Path $repo 'test/performance-budgets.json'
$env:SUIT_PROFILE_ZONES = 'airlockPoll'
$script:finishObservation = {
    Add-Content $testLog @('[Perf] frames 100, mod time total 10.000 ms, avg 0.1000 ms, spikes(>=4.000 ms) 0',
        '[Perf] worst frame: total 1.000 ms', '[Perf] tick distribution: p50<=0.1 ms, p95<=0.5 ms, p99<=1.0 ms',
        '[Perf] zone airlockPoll: calls 4, total 0.040 ms, avg 0.0100 ms, max 0.012 ms',
        '[Perf] counters reset at frame boundary')
}
Start-SuitCheck 'scoped-profile'
Complete-SuitCheck
Assert ($script:SuitCheck.Result.profile.exitCode -eq 0) 'Scoped performance window failed.'
$env:SUIT_PROFILE_ZONES = 'unobservedZone'
Start-SuitCheck 'missing-zone'
$caught = $false
try { Complete-SuitCheck } catch { $caught = $true }
Assert ($caught -and $script:SuitCheck.Result.outcome -eq 'failed') 'Unobserved required work passed its budget.'
Assert-Unlocked
$env:SUIT_PROFILE_WINDOW = $null

# All runner/helper edits must remain parseable without importing the live harness.
foreach ($file in Get-ChildItem (Join-Path $repo 'test/game/*.ps1'), (Join-Path $repo 'tools/*.ps1'), (Join-Path $repo 'packaging/*.ps1')) {
    $tokens = $null; $parseErrors = $null
    $null = [Management.Automation.Language.Parser]::ParseFile($file.FullName, [ref]$tokens, [ref]$parseErrors)
    Assert (-not $parseErrors) "PowerShell parse failed: $($file.FullName): $parseErrors"
}

$script:Run.logs = Join-Path $testRoot 'missing'
$caught = $false
try { Start-SuitCheck 'setup-failure' } catch { $caught = $true }
Assert $caught 'Missing input log was accepted.'
Assert-Unlocked
Write-Output 'Suit harness offline lifecycle tests: PASS'
