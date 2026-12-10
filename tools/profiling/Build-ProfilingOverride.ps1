#requires -Version 7.4
<#
.SYNOPSIS
  Build the profiling DLL and deploy it to its own MO2 mod, "Suit Protocol Profiling".
.DESCRIPTION
  Enable that mod at a higher priority than "Suit Protocol" while profiling. The normal mod and
  the development xmake configuration are not touched.
#>
param([switch] $DisableDevTelemetry)

$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $true
if (-not $env:XSE_SF_MODS_PATH) { throw 'XSE_SF_MODS_PATH is not set.' }
if (Get-Process Starfield -ErrorAction SilentlyContinue) { throw 'Close Starfield before replacing the profiling DLL.' }

$repo = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
$mod = Join-Path $env:XSE_SF_MODS_PATH 'Suit Protocol Profiling'
$savedConfigDir = $env:XMAKE_CONFIGDIR
Push-Location $repo
try {
    $env:XMAKE_CONFIGDIR = Join-Path $repo 'build\profile'
    xmake f -y -m releasedbg -o build/profile --profiling=y "--dev_telemetry=$($DisableDevTelemetry ? 'n' : 'y')"
    xmake build -y 'Suit Protocol'

    $plugins = New-Item -ItemType Directory -Force (Join-Path $mod 'SFSE\Plugins')
    Copy-Item 'build\profile\windows\x64\releasedbg\Suit Protocol.dll', 'build\profile\windows\x64\releasedbg\Suit Protocol.pdb' $plugins -Force
    Write-Host "Profiling override deployed to $mod"
} finally {
    Pop-Location
    $env:XMAKE_CONFIGDIR = $savedConfigDir
}
