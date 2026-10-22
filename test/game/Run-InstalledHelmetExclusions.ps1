#requires -Version 7.2
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$BenchDirectory,
    [Parameter(Mandatory)][string]$CasesPath
)
$ErrorActionPreference = 'Stop'
$null = . (Join-Path $PSScriptRoot '../../tools/Test-HelmetFits.ps1') -Action Status -BenchDirectory $BenchDirectory
. (Join-Path $PSScriptRoot 'Harness.ps1') -DefinitionsOnly
Start-SuitCheck -Name 'installed-helmet-exclusions' -SourcePath $PSCommandPath -RequireCell 0x2BE3A9
try {
    if (-not $script:Run.expectExcluded) { throw 'Start with -ExpectExcluded for this negative acceptance check.' }
    $catalog = Read-JsonFile (Join-Path $script:Run.path '50-installed.json')
    $report = Read-JsonFile (Join-Path $script:Run.path 'fit-report.json')
    $cases = @(Read-JsonFile (Resolve-Path -LiteralPath $CasesPath).Path)
    if (-not $cases.Count) { throw 'No cases supplied.' }
    Copy-Item -LiteralPath $CasesPath -Destination (Join-Path $script:Run.path ($attempt+'-exclusion-cases.json'))
    Command 'cgf "Game.ForceThirdPerson"'
    foreach ($case in $cases) {
        if ($case.formId -notmatch '^[0-9A-F]{8}$') { throw 'Each case requires an uppercase runtime FormID.' }
        $helmet = @($report.helmets | Where-Object form -EQ $case.form)
        $pair = @($catalog.fits | Where-Object {
            $helmet.Count -eq 1 -and $_.ground -eq $helmet[0].ground -and $_.worn -eq $helmet[0].wornMale
        })
        if ($pair.Count -ne 1 -or -not $pair[0].disabled) { throw 'Expected an explicitly excluded installed pair.' }
        $mark = Get-LogMark
        Command @('player.setav 000B120B 0','player.setav 000B120D 0',('player.additem '+$case.formId+' 1'),('player.equipitem '+$case.formId),
            'cgf "SuitProtocolNative.ForceReconciliation"','cgf "SuitProtocolNative.SetEnvironmentState" 1','player.setangle z 240')
        $null = Wait-PlayerSettled SEALED -NoPending
        Command 'cgf "SuitProtocolNative.DebugDumpHelmet"'
        $null = Wait-Observed 'equipped excluded helmet' { Since $mark } { param($s)
            $s -match ('diagnostic: helmet '+$case.formId+" '"+[regex]::Escape($helmet[0].editorId)+"'") -and
            $s -match 'model alignment: none \(profile placement\)'
        } 5
        $null = Save-Capture ($attempt+'-'+$case.formId+'-worn')
        $cycle = Get-LogMark
        Command 'player.setav 000B120B 1'
        $unsealed = Wait-PlayerSettled UNSEALED -NoPending
        if ($unsealed -notmatch 'NO_FITTED_PROFILE.*fitted=false' -or $unsealed -notmatch 'vanillaHidePreferenceAV=1\.000 ') {
            throw 'Unsupported helmet did not use the expected automatic fallback.'
        }
        $null = Save-Capture ($attempt+'-'+$case.formId+'-hidden')
        Command 'player.setav 000B120B 0'
        $null = Wait-PlayerSettled SEALED -NoPending
        $events = Since $cycle
        if ($events -match 'OSF scene|\[HelmetFit\] scene|\[HelmetAppearance\] applied|\[E\]|contract rejected|visual creation failed') {
            throw 'Excluded helmet unexpectedly animated, applied a fit, or logged an error.'
        }
        Record ($case.formId+'-automatic-instant-fallback')
    }
    $script:result.outcome = 'passed-exclusion-fallback-pending-visual-review'
} catch { Set-SuitCheckFailure $_; throw } finally { Complete-SuitCheck }
