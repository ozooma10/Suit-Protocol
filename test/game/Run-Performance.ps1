#requires -Version 7.2
param([string]$Label = 'baseline', [int]$Seconds = 20, [int]$Cycles = 3)
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'Harness.ps1')
Start-SuitCheck -Name ('performance-' + $Label) -SourcePath $PSCommandPath -RequireAutomatic -Details @{label=$Label; seconds=$Seconds; cycles=$Cycles; windows=@()}

function Dump-Perf([string]$Name) {
    $mark = Get-LogMark
    Command 'cgf "SuitProtocolNative.DebugDumpPerf"'
    $text = Wait-Observed 'perf boundary' { Since $mark } { param($s) $s -match '\[Perf\] counters reset at frame boundary' } 10
    $text | Set-Content -LiteralPath ($script:SuitCheck.Path + '-' + $Name + '.log')
    return $text
}
function Measure-Window([string]$Name, [scriptblock]$Work) {
    $null = Dump-Perf ($Name + '-preceding')
    $sceneMark = Get-LogMark
    $before = Get-GameState
    $process = Get-OwnedGame
    $process.Refresh()
    $threadsBefore = @($process.Threads | ForEach-Object { @{id=$_.Id; cpuMs=$_.TotalProcessorTime.TotalMilliseconds} })
    $ioBefore = Get-CimInstance Win32_Process -Filter ('ProcessId=' + $process.Id) | Select-Object ReadOperationCount,WriteOperationCount,ReadTransferCount,WriteTransferCount
    $cpu = $process.TotalProcessorTime.TotalMilliseconds
    $clock = [Diagnostics.Stopwatch]::StartNew()
    & $Work
    $elapsed = $clock.Elapsed.TotalMilliseconds
    $process.Refresh()
    $cpu = $process.TotalProcessorTime.TotalMilliseconds - $cpu
    $threadsAfter = @($process.Threads | ForEach-Object { @{id=$_.Id; cpuMs=$_.TotalProcessorTime.TotalMilliseconds} })
    $ioAfter = Get-CimInstance Win32_Process -Filter ('ProcessId=' + $process.Id) | Select-Object ReadOperationCount,WriteOperationCount,ReadTransferCount,WriteTransferCount
    $after = Get-GameState
    $text = Dump-Perf $Name
    if ($text -notmatch '\[Perf\] frames [1-9]') { throw "No mod ticks in $Name" }
    $sceneText = Since $sceneMark
    $starts = @([regex]::Matches($sceneText, "OSF scene '[^']+' -> handle 0x(?!00000000)[0-9a-f]+ actor=" )).Count
    if (($Name -eq 'cold-arrival' -and $starts -lt 2) -or ($Name -like 'warm-cycle-*' -and $starts -lt 4)) { throw "Intended scenes did not run in $Name" }
    $result.windows += @{name=$Name; elapsedMs=$elapsed; processCpuMs=$cpu; before=$before; after=$after; perf=$text;
        threadsBefore=$threadsBefore; threadsAfter=$threadsAfter; ioBefore=$ioBefore; ioAfter=$ioAfter; sceneStarts=$starts}
    Write-JsonFile ($script:SuitCheck.Path + '.json') $result
    Record $Name
}
function Both([bool]$Sealed) {
    $arg = $Sealed.ToString().ToLowerInvariant()
    Command ('cgf "SuitProtocolNative.RequestState" ' + $arg + ' 1 50 0')
    Command ('cgf "SuitProtocolNative.DebugRequestCompanionState" 22918 ' + $arg)
    $null = Wait-PlayerSettled $(if ($Sealed) {'SEALED'} else {'UNSEALED'})
    $null = Wait-CompanionSettled $(if ($Sealed) {2} else {0})
}
try {
    $result.candidate = Read-JsonFile (Join-Path $script:Run.path 'payload.json')
    Copy-Item -LiteralPath (Join-Path $script:ProfileRoot 'modlist.txt') -Destination ($script:SuitCheck.Path + '-modlist.txt')
    foreach ($ini in 'Starfield.ini','StarfieldCustom.ini','StarfieldPrefs.ini') {
        Copy-Item -LiteralPath (Join-Path $script:ProfileRoot $ini) -Destination ($script:SuitCheck.Path + '-' + $ini)
    }
    $null = Get-Dump Both
    Measure-Window 'exterior-idle' { Start-Sleep -Seconds $Seconds }
    Command 'cgf "SuitProtocolFollowerTest.FollowSarah"'
    $null = Wait-CompanionSettled 2
    Measure-Window 'exterior-companion' { Start-Sleep -Seconds $Seconds }
    Measure-Window 'cold-arrival' {
        Command 'coc QASmoke'
        $null = Wait-Cell 0x2BE3A9 -AllowMenus
        Command '00005986.moveto player 1.5 2 0'
        $null = Wait-PlayerSettled UNSEALED
        $null = Wait-CompanionSettled 0
    }
    $null = Save-Capture ($attempt + '-stowed-' + $Label)
    Measure-Window 'interior-stowed' { Start-Sleep -Seconds $Seconds }
    for ($cycle = 1; $cycle -le $Cycles; ++$cycle) {
        Measure-Window ('warm-cycle-' + $cycle) { Both $true; Both $false }
    }
    $null = Save-Capture ($attempt + '-cycled-' + $Label)
    # A populated vanilla interior, reached through the actual reference's cell.
    Measure-Window 'cydonia-arrival' {
        Command 'player.moveto 002B3BC7'
        $null = Wait-Cell 0x2B3DA2 -AllowMenus
        Command '00005986.moveto player 1.5 2 0'
        $null = Wait-PlayerSettled UNSEALED
        $null = Wait-CompanionSettled 0
    }
    Measure-Window 'cydonia-idle' { Start-Sleep -Seconds $Seconds }
    $null = Get-Dump Both
    Assert-FixtureUnchanged (Read-JsonFile (Join-Path $script:FixtureRoot 'fixture.json'))
    $result.outcome = 'passed-measurement'
} catch { Set-SuitCheckFailure $_; throw } finally { Complete-SuitCheck }
