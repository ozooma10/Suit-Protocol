#requires -Version 7.2
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$CasesPath,
    [ValidateSet('male','female')][string]$Sex = 'male',
    [switch]$Automatic,
    [switch]$ExpectLegacyFemale,
    [ValidatePattern('^[a-z0-9-]*$')][string]$Tag = '',
    [ValidateRange(0,10)][double]$CaptureSettleSeconds = 0,
    [double]$FrontAngle = 240,
    [double]$StowAngle = 60,
    [int]$Skip = 0,
    [int]$Count = 100
)
$ErrorActionPreference = 'Stop'
$caseSource = (Resolve-Path -LiteralPath $CasesPath).Path
$repo = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..\..'))
$null = . (Join-Path $repo 'tools\Test-Arrival.ps1') -Action Status
$lock = [IO.File]::Open((Join-Path $script:HarnessRoot 'state\runner.lock'), [IO.FileMode]::OpenOrCreate, [IO.FileAccess]::ReadWrite, [IO.FileShare]::None)
try {
    $state = Get-GameState
    if (-not $state.loaded -or $state.snapshotStale -or $state.cellFormId -ne 0x2BE3A9) { throw 'Owned loaded QASmoke fixture required.' }
    # Sex is a label for the separately observed fixture, not a command to mutate it.
    if ($Sex -eq 'female') {
        $proof = Read-JsonFile (Join-Path $script:Run.path 'female-fixture.json')
        if (-not $proof -or $proof.observedSex -ne 1 -or $proof.sessionId -ne $state.sessionId) {
            throw 'Observe female sex through HelmetVariantFixture.RecordSex in this session first.'
        }
    }
    $cases = @(Get-Content -LiteralPath $caseSource -Raw | ConvertFrom-Json | Select-Object -Skip $Skip -First $Count)
    if ($cases | Where-Object { $_.formId -eq '0001754F' -or $_.editorId -match 'Mark1' }) { throw 'Mark I is excluded.' }
    Copy-Item -LiteralPath $PSCommandPath -Destination $script:Run.path -Force
    Copy-Item -LiteralPath $caseSource -Destination (Join-Path $script:Run.path ([IO.Path]::GetFileName($caseSource))) -Force
    $logPath = Join-Path $script:Run.logs 'Suit Protocol.log'
    function Command([string]$Text) { $null = Invoke-ConsoleCommand $Text }
    function LinesSince([int]$Offset) { return @(Get-Content -LiteralPath $logPath | Select-Object -Skip $Offset) }
    function Probe {
        $offset = @(Get-Content -LiteralPath $logPath).Count
        Command 'cgf "SuitProtocolNative.DebugDumpProtocol"'
        $timer = [Diagnostics.Stopwatch]::StartNew()
        do {
            $sample = (LinesSince $offset) -join "`n"
            if ($sample -match '\[ProtocolDump\] automatic') { return $sample }
            Start-Sleep -Milliseconds 100
        } while ($timer.Elapsed.TotalSeconds -lt 3)
        throw 'Fresh protocol dump did not complete.'
    }
    function Endpoint([string]$Target) {
        $timer = [Diagnostics.Stopwatch]::StartNew()
        do {
            $sample = Probe
            if ($sample -match "phase=$Target stable=$Target desired=$Target visual=$Target" -and
                $sample -match 'active=false helmetHold=false' -and $sample -match 'pending=NONE') { return $sample }
            Start-Sleep -Milliseconds 450
        } while ($timer.Elapsed.TotalSeconds -lt 15)
        throw "Endpoint did not settle at $Target : $sample"
    }
    foreach ($case in $cases) {
        if (Test-Path -LiteralPath (Join-Path $script:Run.path 'pause-helmet-sweep')) {
            Write-Output 'Paused between cases; remaining cases have not run.'
            break
        }
        $mode = if ($Automatic) { 'auto' } else { 'manual' }
        $name = "$Sex-$mode-$($case.formId)"
        if ($Tag) { $name += '-' + $Tag }
        $resultPath = Join-Path $script:Run.path ($name + '.json')
        if (Test-Path -LiteralPath $resultPath) { throw "Existing case evidence: $name" }
        $offset = @(Get-Content -LiteralPath $logPath).Count
        $result = @{case=$case;sex=$Sex;mode=$mode;outcome='running';visualReview='pending';started=[DateTimeOffset]::UtcNow.ToString('o')}
        try {
            # A repeat of the already-equipped form must rebuild its hip clone
            # too, so the per-case material assertion has independent evidence.
            Command ('player.unequipitem ' + $case.formId)
            Start-Sleep -Milliseconds 250
            Command ('player.additem ' + $case.formId + ' 1')
            Command ('player.equipitem ' + $case.formId)
            Command 'player.setav 000B120B 0'
            Command 'player.setav 000B120D 0'
            Command 'cgf "SuitProtocolNative.ForceReconciliation"'
            Command 'cgf "SuitProtocolNative.SetEnvironmentState" 1'
            Command ('player.setangle z ' + $FrontAngle)
            $result.baseline = Endpoint 'SEALED'
            Command 'cgf "SuitProtocolNative.DebugDumpHelmet"'
            Start-Sleep -Milliseconds 200
            $selection = (LinesSince $offset) -join "`n"
            if ($selection -notmatch ("diagnostic: helmet " + $case.formId + ' ')) { throw 'Requested armor was not observed equipped.' }
            $fitted = $Sex -eq 'male' -or -not $ExpectLegacyFemale
            $expectedFit = if ($fitted) { $case.fit } else { 'none \(legacy placement\)' }
            if ($selection -notmatch ("model alignment: " + $expectedFit)) { throw 'Unexpected model-fit selection.' }
            if ($fitted -and $selection -notmatch ('\[HelmetModel\] ARMA .* sex=' + $Sex + ' ')) {
                throw 'Native model-selection sex does not match the fixture.'
            }
            $result.worn = Save-Capture ($name + '-worn')
            $cycleOffset = @(Get-Content -LiteralPath $logPath).Count
            if ($Automatic) { Command 'player.setav 000B120B 1' }
            else { Command 'cgf "SuitProtocolNative.ToggleManual"' }
            if ($fitted -or -not $Automatic -or $case.formId -eq '001E2B17') {
                Start-Sleep -Milliseconds 2200
                $result.lift = Invoke-Input 'capture' @('--path',(Join-Path $script:Run.path ($name+'-lift.png')),'--frames','3','--interval-ms','300','--timeout-ms','12000')
                if (-not $result.lift.completed) { throw 'Removal capture incomplete.' }
            }
            $result.unsealed = Endpoint 'UNSEALED'
            if ($Automatic -and $result.unsealed -notmatch 'vanillaHidePreferenceAV=1\.000 ') {
                throw 'Automatic stimulus did not settle at preference 1; do not accept its rendered result.'
            }
            Command ('player.setangle z ' + $StowAngle)
            Start-Sleep -Milliseconds ([int](200 + 1000 * $CaptureSettleSeconds))
            $graphOffset = @(Get-Content -LiteralPath $logPath).Count
            Command 'cgf "SuitProtocolNative.DebugDumpHelmet"'
            $graphTimer = [Diagnostics.Stopwatch]::StartNew()
            do {
                $result.hipGraph = (LinesSince $graphOffset) -join "`n"
                if ($result.hipGraph -match 'computed proxy from root:') { break }
                Start-Sleep -Milliseconds 100
            } while ($graphTimer.Elapsed.TotalSeconds -lt 3)
            if (-not $ExpectLegacyFemale) {
                if ($result.hipGraph -notmatch 'proxy=present location=stow desiredVisible=true') { throw 'Stow proxy is missing.' }
                $actual = [regex]::Match($result.hipGraph, 'transform proxy from root:.* S ([0-9.]+) R')
                $expected = [regex]::Match($result.hipGraph, 'transform computed proxy from root:.* S ([0-9.]+) R')
                if (-not $actual.Success -or -not $expected.Success -or
                    [double]$actual.Groups[1].Value -lt 0.1 -or
                    [Math]::Abs([double]$actual.Groups[1].Value - [double]$expected.Groups[1].Value) -gt 0.001) {
                    throw 'Stow world scale did not follow the visible local transform.'
                }
            }
            $result.hip = Save-Capture ($name + '-hip')
            Command ('player.setangle z ' + $FrontAngle)
            if ($Automatic) { Command 'player.setav 000B120B 0' }
            else { Command 'cgf "SuitProtocolNative.ToggleManual"' }
            if ($fitted -or -not $Automatic -or $case.formId -eq '001E2B17') {
                Start-Sleep -Milliseconds 2600
                $result.seat = Invoke-Input 'capture' @('--path',(Join-Path $script:Run.path ($name+'-seat.png')),'--frames','3','--interval-ms','300','--timeout-ms','12000')
                if (-not $result.seat.completed) { throw 'Equip capture incomplete.' }
            }
            $result.sealed = Endpoint 'SEALED'
            $cycle = (LinesSince $cycleOffset) -join "`n"
            $lines = LinesSince $offset
            $result.appearanceCalls = @($lines | Select-String '\[HelmetAppearance\] applied').Count
            $result.sceneStarts = @($cycle -split "`n" | Select-String '\[Runtime\] OSF scene').Count
            $result.errors = @($lines | Select-String '\[E\]|REJECTED|contract rejected|ambiguous scene props|visual creation failed')
            if ($result.errors.Count) { throw 'Runtime errors in case log.' }
            if ($fitted) {
                $removal = if ($Automatic) { 'head_to_stowed' } else { 'head_to_held' }
                if ($result.appearanceCalls -lt 3 -or $cycle -notmatch $removal -or
                    $cycle -notmatch 'stowed_to_head' -or $cycle -notmatch ('\[HelmetFit\] scene .* applied ' + $case.fit)) { throw 'Fitted cycle or appearance application missing.' }
            } elseif ($result.appearanceCalls -ne 0 -or $cycle -match '\[HelmetFit\] scene') { throw 'Female guard unexpectedly bypassed.' }
            if ($fitted) { $result.behavior = "verified-$Sex-fitted-animation" }
            elseif ($Automatic -and $Sex -eq 'female' -and $case.formId -ne '001E2B17') {
                if ($result.sceneStarts -ne 0 -or $result.unsealed -notmatch 'NO_FITTED_PROFILE.*fitted=false') { throw 'Expected unsupported female fallback missing.' }
                $result.behavior = 'unsupported-female-instant-fallback'
            } elseif ($Sex -eq 'female') {
                if ($result.sceneStarts -ne 2) { throw 'Expected both legacy removal/equip scenes.' }
                $result.behavior = 'legacy-uncorrected-animation'
            }
            $result.outcome = 'passed'
            Write-Output "$name $($case.editorId): $($result.behavior); appearances=$($result.appearanceCalls)"
        } catch {
            $result.outcome = 'failed'
            $result.error = $_.ToString()
            throw
        } finally {
            $result.finished = [DateTimeOffset]::UtcNow.ToString('o')
            $result.state = Get-GameState
            LinesSince $offset | Set-Content -LiteralPath (Join-Path $script:Run.path ($name+'.log'))
            Write-JsonFile $resultPath $result
        }
    }
} finally { $lock.Dispose() }
