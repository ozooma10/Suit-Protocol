#requires -Version 7.2
<#
.SYNOPSIS
  Analyze, rank, diff, and visualize Suit Protocol offline bench or live profiler captures.
.EXAMPLE
  .\tools\profiling\Show-ProfileStats.ps1
.EXAMPLE
  .\tools\profiling\Show-ProfileStats.ps1 -Path build/suit-protocol-bench.json -SortBy allocs -OnlyAllocating
.EXAMPLE
  .\tools\profiling\Show-ProfileStats.ps1 -Path after.stats.json -Compare before.stats.json -Html build/profiles/diff.html -OpenHtml
#>
[CmdletBinding()]
param(
    [string]$Path = (Join-Path ([Environment]::GetFolderPath('MyDocuments')) 'My Games\Starfield\SFSE\SuitProtocol\profiles'),
    [string]$Compare,
    [ValidateSet('auto', 'p95', 'p50', 'mean', 'self', 'total', 'max', 'allocs', 'bytes', 'count', 'per_frame', 'jitter', 'delta')][string]$SortBy = 'auto',
    [ValidateRange(1, 1000)][int]$Top = 35,
    [string]$Category,
    [string]$Tier,
    [string]$Filter,
    [switch]$OnlyAllocating,
    [string]$Html,
    [switch]$OpenHtml,
    [string]$JsonOut,
    [string]$Python = 'python'
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$argsList = @((Join-Path $PSScriptRoot 'Analyze-Profile.py'), $Path, '--sort', $SortBy, '--top', "$Top")
if ($Compare) { $argsList += @('--compare', $Compare) }
if ($Category) { $argsList += @('--category', $Category) }
if ($Tier) { $argsList += @('--tier', $Tier) }
if ($Filter) { $argsList += @('--filter', $Filter) }
if ($OnlyAllocating) { $argsList += '--only-allocating' }
if ($Html) { $argsList += @('--html', $Html) }
if ($JsonOut) { $argsList += @('--json', $JsonOut) }

& $Python @argsList
$code = $LASTEXITCODE
if ($OpenHtml -and $Html -and (Test-Path -LiteralPath $Html)) {
    Start-Process $Html
}
exit $code
