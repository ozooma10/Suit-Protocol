#requires -Version 7.2
param([Parameter(Mandatory)][string]$BenchDirectory,
    [ValidateSet('Complete','BeforeCommit','AfterCommit')][string]$Case = 'Complete')
& (Join-Path $PSScriptRoot 'Run-HelmetMotion.ps1') -BenchDirectory $BenchDirectory -Direction Remove -Case $Case
