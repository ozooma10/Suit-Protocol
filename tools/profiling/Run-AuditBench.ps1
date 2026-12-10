#requires -Version 7.2
<#
.SYNOPSIS
  Build and run Suit Protocol's full offline performance audit bench, HTML dashboard, and baseline diff.
.DESCRIPTION
  Builds `suit-protocol-bench` and `suit-protocol-profiler-test` (in optimized releasedbg/release mode),
  executes all 87+ Core/Util workloads with heap allocation & percentile tracking, saves timestamped
  JSON/CSV/HTML artifacts under build/profiles/, and optionally compares against a saved baseline.
.EXAMPLE
  .\tools\profiling\Run-AuditBench.ps1 -SaveBaseline initial
.EXAMPLE
  .\tools\profiling\Run-AuditBench.ps1 -Compare initial -Category tether -OpenHtml
#>
[CmdletBinding()]
param(
    [string]$Label = 'audit',
    [string]$Filter,
    [string]$Category,
    [string]$Tier,
    [ValidateRange(5, 201)][int]$Samples = 21,
    [switch]$BudgetsOnly,
    [string]$SaveBaseline,
    [string]$Compare,
    [string]$SortBy = 'auto',
    [ValidateRange(1, 500)][int]$Top = 40,
    [switch]$OnlyAllocating,
    [double]$FailOnRegression = -1,
    [switch]$SkipBuild,
    [switch]$OpenHtml,
    [string]$Python = 'python',
    [string]$BudgetFile = (Join-Path $PSScriptRoot '../../test/performance-budgets.json')
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$repo = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
$stamp = Get-Date -Format 'yyyyMMdd-HHmmss'
$safeLabel = ($Label -replace '[^A-Za-z0-9_-]', '-')
$outDir = Join-Path $repo "build/profiles/$stamp-$safeLabel"
$baselinesDir = Join-Path $repo 'build/profiles/baselines'
New-Item -ItemType Directory -Force -Path $outDir | Out-Null

function Resolve-Baseline([string]$NameOrPath) {
    if (Test-Path -LiteralPath $NameOrPath -PathType Leaf) { return (Resolve-Path -LiteralPath $NameOrPath).Path }
    $named = Join-Path $baselinesDir "$NameOrPath.json"
    if (Test-Path -LiteralPath $named -PathType Leaf) { return $named }
    throw "Baseline not found: '$NameOrPath' (checked file path and $named)"
}

Push-Location $repo
try {
    $mode = (& xmake lua -c "import('core.project.config'); config.load(); print(config.get('mode'))").Trim()
    if ($LASTEXITCODE -ne 0 -or $mode -notin @('releasedbg', 'release')) {
        throw "Optimized xmake build required (found mode='$mode'). Run: xmake f -y -m releasedbg"
    }

    if (-not $SkipBuild) {
        Write-Host '==> Building suit-protocol-bench and suit-protocol-profiler-test...' -ForegroundColor Cyan
        & xmake build -y suit-protocol-bench
        if ($LASTEXITCODE -ne 0) { throw 'Failed building suit-protocol-bench.' }
        & xmake build -y suit-protocol-profiler-test
        if ($LASTEXITCODE -ne 0) { throw 'Failed building suit-protocol-profiler-test.' }
    }

    $benchExe = (& xmake lua -c "import('core.project.config'); config.load(); import('core.project.project'); print(project.target('suit-protocol-bench'):targetfile())").Trim()
    $profTestExe = (& xmake lua -c "import('core.project.config'); config.load(); import('core.project.project'); print(project.target('suit-protocol-profiler-test'):targetfile())").Trim()

    Write-Host '==> Measuring profiler core overhead...' -ForegroundColor Cyan
    & $profTestExe --overhead-bench | Tee-Object -FilePath (Join-Path $outDir 'profiler-overhead.log') | Out-Host
    if ($LASTEXITCODE -ne 0) { throw 'suit-protocol-profiler-test failed.' }

    $benchJson = Join-Path $outDir 'bench.json'
    $benchCsv = Join-Path $outDir 'bench.csv'
    $benchArgs = @('--output', $benchJson, '--budgets', (Resolve-Path -LiteralPath $BudgetFile).Path,
                   '--csv', $benchCsv, '--samples', "$Samples")
    if ($Filter) { $benchArgs += @('--filter', $Filter) }
    if ($Category) { $benchArgs += @('--category', $Category) }
    if ($Tier) { $benchArgs += @('--tier', $Tier) }
    if ($BudgetsOnly) { $benchArgs += '--budgets-only' }

    Write-Host '==> Running offline benchmark suite...' -ForegroundColor Cyan
    & $benchExe @benchArgs | Tee-Object -FilePath (Join-Path $outDir 'bench-raw.log') | Out-Host
    $benchExit = $LASTEXITCODE

    if ($SaveBaseline) {
        New-Item -ItemType Directory -Force -Path $baselinesDir | Out-Null
        $safeBase = ($SaveBaseline -replace '[^A-Za-z0-9_-]', '-')
        $dest = Join-Path $baselinesDir "$safeBase.json"
        Copy-Item -LiteralPath $benchJson -Destination $dest -Force
        Write-Host "Saved baseline -> $dest" -ForegroundColor Green
    }

    $htmlPath = Join-Path $outDir 'audit-dashboard.html'
    $auditJson = Join-Path $outDir 'audit-summary.json'
    $analyzeArgs = @(
        (Join-Path $PSScriptRoot 'Analyze-Profile.py'),
        $benchJson,
        '--sort', $SortBy,
        '--top', "$Top",
        '--html', $htmlPath,
        '--json', $auditJson
    )
    if ($OnlyAllocating) { $analyzeArgs += '--only-allocating' }
    if ($Compare) {
        $basePath = Resolve-Baseline $Compare
        $analyzeArgs += @('--compare', $basePath)
    }
    if ($FailOnRegression -ge 0) {
        $analyzeArgs += @('--fail-on-regression', "$FailOnRegression")
    }

    Write-Host ''
    & $Python @analyzeArgs
    $analyzeExit = $LASTEXITCODE

    Write-Host ''
    Write-Host "Artifacts saved under: $outDir" -ForegroundColor Green
    Write-Host "  Dashboard : $htmlPath"
    Write-Host "  Bench JSON: $benchJson"
    Write-Host "  Bench CSV : $benchCsv"

    if ($OpenHtml -and (Test-Path -LiteralPath $htmlPath)) {
        Start-Process $htmlPath
    }

    if ($benchExit -ne 0) { exit $benchExit }
    if ($analyzeExit -ne 0) { exit $analyzeExit }
} finally {
    Pop-Location
}
