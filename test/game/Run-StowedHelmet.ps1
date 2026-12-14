#requires -Version 7.2
param([Parameter(Mandatory)][string]$BenchDirectory)
$ErrorActionPreference = 'Stop'
$null = . (Join-Path $PSScriptRoot '../../tools/Test-Companion.ps1') -Action Status -BenchDirectory $BenchDirectory
. (Join-Path $PSScriptRoot 'Harness.ps1') -DefinitionsOnly
Start-SuitCheck -Name 'stowed-helmet' -SourcePath $PSCommandPath -RequireAutomatic

function Set-StowMode([string]$Mode) {
    Command ('cgf "OSFSettings.SetEnum" "osf.suit-protocol" "proxy.mode" "' + $Mode + '"')
}

$original = $null
try {
    $values = Read-JsonFile (Join-Path $script:Run.settingsValues 'osf.suit-protocol.json')
    $original = $values.values['proxy.mode'] ?? 'clipped'
    $null = Wait-Dump 'breathable=true mode=AUTOMATIC'
    $null = Wait-PlayerSettled UNSEALED -NoPending
    foreach ($mode in 'clipped','tucked','hidden','clipped') {
        Set-StowMode $mode
        $null = Wait-Observed "stowed helmet switched to $mode" {
            $mark = Get-LogMark
            Command 'cgf "SuitProtocolNative.DebugDumpHelmet"'
            $null = Get-Dump
            Since $mark
        } {
            param($s)
            if ($s -notmatch 'diagnostic: helmet 001E2B17 ') { return $false }
            if ($mode -eq 'hidden') {
                # The protocol still requests stow. Hidden must remove the actual model.
                return $s -match 'proxy=absent location=detached .*collision=absent' -and
                    $s -notmatch 'belt tether: visual=present'
            }
            $s -match "proxy=present location=stow desiredVisible=true cachedTarget='C_Hips' collision=absent" -and
                (($mode -eq 'clipped') -eq ($s -match 'belt tether: visual=present location=stow '))
        } 8
        $null = Wait-PlayerSettled UNSEALED -NoPending
        $null = Save-Capture "$attempt-$mode-$($result.checks.Count)"
        Record "stowed-$mode"
    }
} catch { Set-SuitCheckFailure $_; throw } finally {
    Complete-SuitCheck -Cleanup { if ($original) { Set-StowMode $original } }
}
