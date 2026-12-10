#requires -Version 7.2
<#
.SYNOPSIS
  Control the live Suit Protocol profiling override running inside Starfield.
.DESCRIPTION
  Atomically writes command.json into <Documents>\My Games\Starfield\SFSE\SuitProtocol\profiles\
  and waits for acknowledgement in status.json.
.EXAMPLE
  .\tools\profiling\Invoke-Profiler.ps1 -Command start -Mode trace -Label cydonia-stowed -Focus
.EXAMPLE
  .\tools\profiling\Invoke-Profiler.ps1 -Command dump -Label cydonia-stowed -Show -Focus
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory)][ValidateSet('start', 'stop', 'dump', 'mark', 'reset', 'status')][string]$Command,
    [ValidateSet('stats', 'trace')][string]$Mode,
    [string]$Label,
    [ValidateSet('on', 'off')][string]$AutoDump,
    [ValidateRange(1024, 4194304)][int]$RingEvents,
    [switch]$Reset,
    [switch]$Focus,
    [switch]$Show,
    [string]$Html,
    [switch]$PassThru,
    [ValidateRange(1, 600)][int]$TimeoutSec = 60,
    [string]$Directory = (Join-Path ([Environment]::GetFolderPath('MyDocuments')) 'My Games\Starfield\SFSE\SuitProtocol\profiles')
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$game = @(Get-Process -Name Starfield -ErrorAction SilentlyContinue)
if ($game.Count -ne 1) { throw "Expected exactly one running Starfield process; found $($game.Count)." }
if (-not (Test-Path -LiteralPath $Directory -PathType Container)) {
    throw "No profiler directory at $Directory. Is the 'Suit Protocol Profiling' override enabled in MO2?"
}

$statusPath = Join-Path $Directory 'status.json'
function Read-Status {
    for ($attempt = 0; $attempt -lt 5; $attempt++) {
        try {
            if (-not (Test-Path -LiteralPath $statusPath)) { return $null }
            $stream = [IO.File]::Open($statusPath, [IO.FileMode]::Open, [IO.FileAccess]::Read,
                [IO.FileShare]::ReadWrite -bor [IO.FileShare]::Delete)
            try {
                $reader = [IO.StreamReader]::new($stream)
                try { return $reader.ReadToEnd() | ConvertFrom-Json -AsHashtable }
                finally { $reader.Dispose() }
            } finally { $stream.Dispose() }
        } catch { Start-Sleep -Milliseconds 50 }
    }
    return $null
}

$before = Read-Status
$previousSequence = if ($before) { [int64]$before.sequence } else { -1 }
$previousCommandAt = if ($before -and $before.lastCommand) { $before.lastCommand.at } else { $null }
$previousDumpAt = if ($before -and $before.lastDump) { $before.lastDump.at } else { $null }

$request = [ordered]@{ command = $Command }
if ($Mode) { $request.mode = $Mode }
if ($Label) { $request.label = $Label }
if ($AutoDump) { $request.autoDump = ($AutoDump -eq 'on') }
if ($RingEvents) { $request.ringEvents = $RingEvents }
if ($Reset) { $request.reset = $true }

$commandPath = Join-Path $Directory 'command.json'
if (Test-Path -LiteralPath $commandPath) {
    throw "A previous command is still pending at $commandPath. Focus Starfield or delete the stale file."
}
$temp = "$commandPath.$([guid]::NewGuid()).tmp"
try {
    $request | ConvertTo-Json -Compress | Set-Content -LiteralPath $temp -Encoding utf8NoBOM
    [IO.File]::Move($temp, $commandPath)
} finally {
    if (Test-Path -LiteralPath $temp) { [IO.File]::Delete($temp) }
}

if ($Focus) {
    $null = (New-Object -ComObject WScript.Shell).AppActivate($game[0].Id)
} else {
    Write-Host 'Waiting for Starfield to read command.json (focus the game or pass -Focus)...' -ForegroundColor DarkGray
}

$deadline = [DateTime]::UtcNow.AddSeconds($TimeoutSec)
$status = $null
do {
    Start-Sleep -Milliseconds 250
    if (-not (Get-Process -Id $game[0].Id -ErrorAction SilentlyContinue)) {
        throw 'Starfield exited before acknowledging the profiler command.'
    }
    $current = Read-Status
    if ($current -and [int64]$current.sequence -gt $previousSequence -and $current.lastCommand -and
        $current.lastCommand.at -ne $previousCommandAt -and $current.lastCommand.command -eq $Command) {
        $status = $current
    }
} while (-not $status -and [DateTime]::UtcNow -lt $deadline)

if (-not $status) {
    throw "No acknowledgement within $TimeoutSec s. Ensure Starfield is focused and in gameplay."
}
if (-not $status.lastCommand.ok) {
    throw "Profiler rejected '$Command': $($status.lastCommand.error)"
}

if ($Command -eq 'dump') {
    $expectedLabel = if ($Label) { $Label } else { $status.label }
    while (-not ($status.lastDump -and $status.lastDump.at -ne $previousDumpAt -and $status.lastDump.reason -ceq 'command') -and
           [DateTime]::UtcNow -lt $deadline) {
        Start-Sleep -Milliseconds 250
        $current = Read-Status
        if ($current) { $status = $current }
    }
    if (-not ($status.lastDump -and $status.lastDump.at -ne $previousDumpAt)) {
        throw "Dump did not finish within $TimeoutSec s; inspect Suit Protocol.log for '[Profile]'."
    }
    if ($status.lastDump.error) { throw "Dump failed: $($status.lastDump.error)" }
}

Write-Host "Suit Protocol Profiler: mode=$($status.mode), label='$($status.label)', autoDump=$($status.autoDump), ring=$($status.ringEvents)" -ForegroundColor Green
if ($status.lastDump) {
    if ($status.lastDump.stats) { Write-Host "  stats: $($status.lastDump.stats)" }
    if ($status.lastDump.trace) { Write-Host "  trace: $($status.lastDump.trace)  (open in https://ui.perfetto.dev)" }
}
if ($Show -and $Command -eq 'dump' -and $status.lastDump.stats) {
    $showParams = @{ Path = $status.lastDump.stats }
    if ($Html) { $showParams.Html = $Html }
    & (Join-Path $PSScriptRoot 'Show-ProfileStats.ps1') @showParams
}
if ($PassThru) { $status }
