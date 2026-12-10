#requires -Version 7.4
<#
.SYNOPSIS
  Run the offline benchmark and write its report and HTML dashboard under build/profiles.
.EXAMPLE
  .\tools\profiling\Run-AuditBench.ps1 -SaveBaseline initial
.EXAMPLE
  .\tools\profiling\Run-AuditBench.ps1 -Compare initial -Category tether -OpenHtml
#>
param(
    [string] $Category,
    [string] $SaveBaseline,
    [string] $Compare,
    [string] $SortBy = 'auto',
    [switch] $OnlyAllocating,
    [switch] $OpenHtml
)

$ErrorActionPreference = 'Stop'
Push-Location (Split-Path (Split-Path $PSScriptRoot -Parent) -Parent)
try {
    $baselines = 'build/profiles/baselines'
    $out = "build/profiles/$(Get-Date -Format 'yyyyMMdd-HHmmss')"
    New-Item -ItemType Directory -Force $out, $baselines | Out-Null

    xmake build -y suit-protocol-bench
    if ($LASTEXITCODE) { exit $LASTEXITCODE }
    $benchArgs = @('--output', "$out/bench.json", '--csv', "$out/bench.csv")
    if ($Category) { $benchArgs += '--category', $Category }
    xmake run suit-protocol-bench @benchArgs
    $benchExit = $LASTEXITCODE
    if (-not (Test-Path "$out/bench.json")) { throw 'The benchmark wrote no report.' }
    if ($SaveBaseline) { Copy-Item "$out/bench.json" "$baselines/$SaveBaseline.json" -Force }

    $analyzeArgs = @("$out/bench.json", '--sort', $SortBy, '--html', "$out/audit-dashboard.html")
    if ($OnlyAllocating) { $analyzeArgs += '--only-allocating' }
    if ($Compare) { $analyzeArgs += '--compare', "$baselines/$Compare.json" }
    python "$PSScriptRoot/Analyze-Profile.py" @analyzeArgs
    $analyzeExit = $LASTEXITCODE
    if ($OpenHtml) { Start-Process (Resolve-Path "$out/audit-dashboard.html") }
    exit ($benchExit ? $benchExit : $analyzeExit)
} finally { Pop-Location }
