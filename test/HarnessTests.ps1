#requires -Version 7.2
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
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

$script:Run.logs = Join-Path $testRoot 'missing'
$caught = $false
try { Start-SuitCheck 'setup-failure' } catch { $caught = $true }
Assert $caught 'Missing input log was accepted.'
Assert-Unlocked
Write-Output 'Suit harness offline lifecycle tests: PASS'
