#requires -Version 7.4
# Full offline check with the current xmake configuration. Stops at the first failure.
param([string] $Python = 'python')

$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $true
Push-Location (Split-Path $PSScriptRoot -Parent)
try {
    xmake build -y 'Suit Protocol'
    xmake test -y
    & $Python -m unittest discover -s test -p 'test_*.py'
    pwsh -NoProfile -File test/HarnessTests.ps1
    xmake build -y suit-protocol-bench
    xmake run suit-protocol-bench
} finally { Pop-Location }
