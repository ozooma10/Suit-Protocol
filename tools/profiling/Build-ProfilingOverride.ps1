#requires -Version 7.2
<#
.SYNOPSIS
  Build and deploy the development-only Suit Protocol profiling override DLL, then restore production config.
.DESCRIPTION
  Configures `--profiling=y` into isolated `build/profile`, builds only `Suit Protocol`, and deploys ONLY
  meta.ini + SFSE/Plugins/Suit Protocol.dll + .pdb to "<XSE_SF_MODS_PATH>\Suit Protocol Profiling".
  Enable that MO2 mod at a higher priority (lower in left pane) than "Suit Protocol" while profiling.
  The normal mod is never modified, its DLL hash is verified unchanged, and normal `--profiling=n` config
  is restored in `finally`.
#>
[CmdletBinding()]
param(
    [switch]$EnableDevTelemetry,
    [switch]$DisableDevTelemetry
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$repo = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
$xmake = Get-Command xmake -ErrorAction Stop
$mods = $env:XSE_SF_MODS_PATH
if (-not $mods) { throw 'XSE_SF_MODS_PATH is not set; cannot locate the MO2 mods directory.' }
if (Get-Process -Name Starfield -ErrorAction SilentlyContinue) {
    throw 'Starfield is running. Close it before replacing the profiling override DLL/PDB.'
}

$baseDll = Join-Path $mods 'Suit Protocol\SFSE\Plugins\Suit Protocol.dll'
$baseHashBefore = if (Test-Path -LiteralPath $baseDll) { (Get-FileHash -LiteralPath $baseDll).Hash } else { $null }

$profileRoot = Join-Path $mods 'Suit Protocol Profiling'
$deployedDir = Join-Path $profileRoot 'SFSE\Plugins'
$deployedDll = Join-Path $deployedDir 'Suit Protocol.dll'
$deployedPdb = Join-Path $deployedDir 'Suit Protocol.pdb'
$builtDll = Join-Path $repo 'build\profile\windows\x64\releasedbg\Suit Protocol.dll'
$builtPdb = Join-Path $repo 'build\profile\windows\x64\releasedbg\Suit Protocol.pdb'

function Invoke-Xmake([string[]]$Arguments, [string]$Failure) {
    & $xmake.Source @Arguments
    if ($LASTEXITCODE -ne 0) { throw "$Failure (exit $LASTEXITCODE)." }
}

$telemetryFlag = if ($EnableDevTelemetry -and -not $DisableDevTelemetry) { '--dev_telemetry=y' } else { '--dev_telemetry=n' }

$failure = $null
Push-Location $repo
try {
    try {
        Invoke-Xmake @('f', '-y', '-p', 'windows', '-a', 'x64', '-m', 'releasedbg', '-o', 'build/profile',
            '--profiling=y', $telemetryFlag) 'Profiling configuration failed'
        Invoke-Xmake @('build', '-y', '-j', '8', 'Suit Protocol') 'Profiling build failed'

        if (-not (Test-Path -LiteralPath $builtDll)) { throw "Built profiling DLL missing: $builtDll" }
        $bytes = [Text.Encoding]::ASCII.GetString([IO.File]::ReadAllBytes($builtDll))
        if (-not $bytes.Contains('SuitProtocolProfilingBuild')) {
            throw 'Built DLL does not contain SuitProtocolProfilingBuild marker.'
        }

        New-Item -ItemType Directory -Force -Path $deployedDir | Out-Null
        Copy-Item -LiteralPath $builtDll -Destination $deployedDll -Force
        if (Test-Path -LiteralPath $builtPdb) {
            Copy-Item -LiteralPath $builtPdb -Destination $deployedPdb -Force
        }
        $metaPath = Join-Path $profileRoot 'meta.ini'
        if (-not (Test-Path -LiteralPath $metaPath)) {
            @(
                '[General]'
                'modid=0'
                'version=0.2.0-profiling'
                'notes=Development-only Suit Protocol profiler override. Disable when not profiling.'
            ) | Set-Content -LiteralPath $metaPath -Encoding utf8NoBOM
        }

        if ((Get-FileHash -LiteralPath $builtDll).Hash -ne (Get-FileHash -LiteralPath $deployedDll).Hash) {
            throw 'Built and deployed profiling DLL hashes differ.'
        }
        $baseHashAfter = if (Test-Path -LiteralPath $baseDll) { (Get-FileHash -LiteralPath $baseDll).Hash } else { $null }
        if ($baseHashAfter -ne $baseHashBefore) {
            throw 'The normal Suit Protocol DLL changed during the profiling override build!'
        }
    } catch {
        $failure = $_
    } finally {
        try {
            Invoke-Xmake @('f', '-y', '-p', 'windows', '-a', 'x64', '-m', 'releasedbg', '-o', 'build',
                '--profiling=n', '--dev_telemetry=y') 'Could not restore normal production xmake configuration'
        } catch {
            if ($failure) { Write-Error $_ -ErrorAction Continue } else { $failure = $_ }
        }
    }
} finally {
    Pop-Location
}

if ($failure) { throw $failure }
Write-Host 'Suit Protocol profiling override built and deployed.' -ForegroundColor Green
Write-Host "  $deployedDll"
Write-Host 'In MO2, enable "Suit Protocol Profiling" at higher priority than "Suit Protocol", then launch Starfield.'
Write-Host 'Use tools/profiling/Invoke-Profiler.ps1 to control captures and Show-ProfileStats.ps1 to audit results.'
