#requires -Version 7.2
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$BenchDirectory,
    [Parameter(Mandatory)][Alias('FixtureFormId')][ValidatePattern('^[0-9a-fA-F]{8}$')][string]$HelmetFormId,
    [string]$AdditionalCasesPath,
    [switch]$IncludeVanillaControls
)
$ErrorActionPreference = 'Stop'
$null = . (Join-Path $PSScriptRoot '../../tools/Test-HelmetFits.ps1') -Action Status -BenchDirectory $BenchDirectory
. (Join-Path $PSScriptRoot 'Harness.ps1') -DefinitionsOnly
Start-SuitCheck -Name 'installed-helmet-cycles' -SourcePath $PSCommandPath -RequireCell 0x2BE3A9
function Motion([string]$Name, [int]$Interval = 600) {
    $state = Get-GameState
    if (-not $state.loaded -or $state.snapshotStale) { throw 'Fresh gameplay is required for capture.' }
    $capture = Invoke-Input capture @('--path',(Join-Path $script:Run.path ($attempt+'-'+$Name+'.png')),'--frames','16','--interval-ms',[string]$Interval,'--timeout-ms','20000')
    if (-not $capture.completed -or @($capture.frames).Count -ne 16) { throw 'Incomplete animation capture.' }
    Write-JsonFile (Join-Path $script:Run.path ($attempt+'-'+$Name+'-capture.json')) $capture
}
function Fits([int]$Mark, [string]$Route, [string]$Fit, [int]$Count) {
    $events = Since $Mark
    $starts = [regex]::Matches($events, ("OSF scene 'suitprotocol.route.helmet."+[regex]::Escape($Route)+"' -> handle (0x[0-9a-f]+) actor=00000014"))
    if ($starts.Count -ne 1) { throw "Expected one $Route scene; observed $($starts.Count)." }
    $handle = $starts[0].Groups[1].Value
    $applied = [regex]::Matches($events, ("\[HelmetFit\] scene $handle applied (\S+) actor=(\w+)"))
    if ($applied.Count -ne $Count) { throw "$Route expected $Count correction applications, observed $($applied.Count)." }
    foreach ($entry in $applied) {
        if ($entry.Groups[1].Value -ne $Fit -or $entry.Groups[2].Value -ne '00000014') { throw 'Wrong correction or actor.' }
    }
    if ($events -match '\[E\]|ambiguous scene props|scene prop update failed|contract rejected|visual creation failed') { throw 'Runtime error during helmet scene.' }
    $script:result.fitChecks += @{route=$Route;fit=$Fit;scene=$handle;applications=$applied.Count}
}
try {
    $script:result.fitChecks = @()
    $catalog = Read-JsonFile (Join-Path $script:Run.path '50-installed.json')
    $report = Read-JsonFile (Join-Path $script:Run.path 'fit-report.json')
    $helmetRecord = if ($script:Run.helmetRecord) { $script:Run.helmetRecord } else { 'suitprotocolhelmetfixture.esm|000801' }
    $specs = @()
    if ($IncludeVanillaControls) {
        $specs += @(
            @{form='starfield.esm|1E2B17';id='001E2B17';name='constellation'},
            @{form='starfield.esm|026BF0';id='00026BF0';name='deimos'})
    }
    if ($AdditionalCasesPath) {
        $specs += @(Read-JsonFile (Resolve-Path -LiteralPath $AdditionalCasesPath).Path)
        Copy-Item -LiteralPath $AdditionalCasesPath -Destination (Join-Path $script:Run.path ($attempt+'-additional-cases.json'))
    }
    # Keep the primary modded case last for the full five-route exercise below.
    $specs += @{form=$helmetRecord;id=$HelmetFormId.ToUpperInvariant();name='modded'}
    if (@($specs.name | Select-Object -Unique).Count -ne $specs.Count) { throw 'Case names must be unique.' }
    $cases = foreach ($spec in $specs) {
        if ($spec.id -cnotmatch '^[0-9A-F]{8}$' -or $spec.name -cnotmatch '^[a-z0-9-]+$') { throw 'Invalid case ID or capture name.' }
        $helmet = @($report.helmets | Where-Object form -EQ $spec.form)
        if ($helmet.Count -ne 1) { throw 'Missing installed helmet record.' }
        $fit = @($catalog.fits | Where-Object { $_.ground -eq $helmet[0].ground -and $_.worn -eq $helmet[0].wornMale -and $_.ContainsKey('id') })
        if ($fit.Count -ne 1) { throw 'Missing generated correction.' }
        @{formId=$spec.id;editorId=$helmet[0].editorId;fit=$fit[0].id;name=$spec.name}
    }
    Write-JsonFile (Join-Path $script:Run.path ($attempt+'-cases.json')) $cases
    Command 'cgf "Game.ForceThirdPerson"'
    foreach ($case in $cases) {
        $mark = Get-LogMark
        Command ('player.additem '+$case.formId+' 1')
        Command ('player.equipitem '+$case.formId)
        Command @('player.setav 000B120B 0','player.setav 000B120D 0','cgf "SuitProtocolNative.ForceReconciliation"','player.setangle z 240')
        $null = Wait-Dump 'breathable=true'
        $null = Wait-PlayerSettled SEALED -NoPending
        Command 'cgf "SuitProtocolNative.DebugDumpHelmet"'
        $null = Wait-Observed 'equipped helmet and generated fit' { Since $mark } { param($s)
            $s -match ('diagnostic: helmet '+$case.formId+" '"+[regex]::Escape($case.editorId)+"'") -and
            $s -match ('model alignment: '+[regex]::Escape($case.fit)+';')
        } 5
        $null = Save-Capture ($attempt+'-'+$case.name+'-worn')
        $mark = Get-LogMark
        Command 'cgf "SuitProtocolNative.ToggleManual"'
        Motion ($case.name+'-remove')
        $null = Wait-PlayerSettled UNSEALED -NoPending
        Fits $mark head_to_held $case.fit 3
        Command 'player.setangle z 60'
        $null = Save-Capture ($attempt+'-'+$case.name+'-hip')
        Command 'player.setangle z 240'
        $mark = Get-LogMark
        Command 'cgf "SuitProtocolNative.ToggleManual"'
        Motion ($case.name+'-equip') 450
        $null = Wait-PlayerSettled SEALED -NoPending
        Fits $mark stowed_to_head $case.fit 2
        Record ($case.name+'-manual-cycle')
    }
    # The modded case remains equipped. Exercise the other three routes using
    # the production preference input and held-dwell reversal.
    Command 'cgf "SuitProtocolNative.ForceReconciliation"'
    $null = Wait-Dump 'breathable=true'
    $mark = Get-LogMark
    Command 'player.setav 000B120B 1'
    Motion 'modded-automatic-remove'
    $null = Wait-PlayerSettled UNSEALED -NoPending
    Fits $mark head_to_stowed $case.fit 3
    Record 'modded-automatic-removal'
    $mark = Get-LogMark
    Command 'cgf "SuitProtocolNative.ToggleHelmetHold"'
    $null = Wait-Observed 'player carry hold' { Get-Dump } { param($s) $s -match 'helmetHold=true holdHandle=[1-9]' } 15
    Command 'cgf "SuitProtocolNative.ToggleHelmetHold"'
    Motion 'modded-hold'
    $null = Wait-PlayerSettled UNSEALED -NoPending
    Fits $mark hold $case.fit 3
    Record 'modded-hold-cycle'
    $mark = Get-LogMark
    Command 'player.setav 000B120B 0'
    Motion 'modded-automatic-equip' 450
    $null = Wait-PlayerSettled SEALED -NoPending
    Fits $mark stowed_to_head $case.fit 2
    $mark = Get-LogMark
    Command 'cgf "SuitProtocolNative.ToggleManual"'
    $null = Wait-Observed 'player held dwell' { Get-Dump } { param($s) $s -match 'active=true helmetHold=true' } 15
    Command 'cgf "SuitProtocolNative.ToggleManual"'
    Motion 'modded-held-reversal' 450
    $null = Wait-PlayerSettled SEALED -NoPending
    Fits $mark head_to_held $case.fit 2
    Fits $mark held_to_head $case.fit 1
    Record 'modded-held-countermand'
    $script:result.outcome = 'passed-native-and-capture-pending-visual-review'
} catch { Set-SuitCheckFailure $_; throw } finally { Complete-SuitCheck }
