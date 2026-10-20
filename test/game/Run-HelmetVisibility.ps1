#requires -Version 7.2
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$CasesPath,
    [ValidateSet('male','female')][string]$Sex = 'female',
    [double]$FrontAngle = 240,
    [double]$StowAngle = 60
)
$ErrorActionPreference = 'Stop'
$caseSource = (Resolve-Path -LiteralPath $CasesPath).Path
$repo = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..\..'))
$null = . (Join-Path $repo 'tools\Test-Arrival.ps1') -Action Status
$lock = [IO.File]::Open((Join-Path $script:HarnessRoot 'state\runner.lock'), [IO.FileMode]::OpenOrCreate, [IO.FileAccess]::ReadWrite, [IO.FileShare]::None)
$styleChanged = $false
try {
    $state = Get-GameState
    if (-not $state.loaded -or $state.snapshotStale -or $state.cellFormId -ne 0x2BE3A9) { throw 'Owned loaded QASmoke fixture required.' }
    if ($Sex -eq 'female') {
        $proof = Read-JsonFile (Join-Path $script:Run.path 'female-fixture.json')
        if (-not $proof -or $proof.observedSex -ne 1 -or $proof.sessionId -ne $state.sessionId) { throw 'Current-session female fixture proof required.' }
    }
    $cases = @(Get-Content -LiteralPath $caseSource -Raw | ConvertFrom-Json)
    if ($cases | Where-Object { $_.formId -eq '0001754F' -or $_.editorId -match 'Mark1' }) { throw 'Mark I is excluded.' }
    Copy-Item -LiteralPath $PSCommandPath -Destination $script:Run.path -Force
    $valuesPath = Join-Path $script:StateRoot 'settings-values\osf.suit-protocol.json'
    $values = Read-JsonFile $valuesPath
    $oldStyle = $values.values['animation.automaticStyle']
    if (-not $oldStyle) { $oldStyle = 'adaptive' }
    Copy-Item -LiteralPath $valuesPath -Destination (Join-Path $script:Run.path "$Sex-instant-settings-before.json")
    $logPath = Join-Path $script:Run.logs 'Suit Protocol.log'
    function Command([string]$Text) { $null = Invoke-ConsoleCommand $Text }
    function LinesSince([int]$Offset) { return @(Get-Content -LiteralPath $logPath | Select-Object -Skip $Offset) }
    function Dump([string]$Kind, [string]$EndPattern) {
        $offset = @(Get-Content -LiteralPath $logPath).Count
        Command ('cgf "SuitProtocolNative.DebugDump' + $Kind + '"')
        $timer = [Diagnostics.Stopwatch]::StartNew()
        do {
            $sample = (LinesSince $offset) -join "`n"
            if ($sample -match $EndPattern) { return $sample }
            Start-Sleep -Milliseconds 100
        } while ($timer.Elapsed.TotalSeconds -lt 3)
        throw "Fresh $Kind dump incomplete."
    }
    function Endpoint([string]$Target) {
        $timer = [Diagnostics.Stopwatch]::StartNew()
        do {
            $sample = Dump 'Protocol' '\[EnvironmentProbe\] ship inSpace='
            if ($sample -match "phase=$Target stable=$Target desired=$Target visual=$Target" -and
                $sample -match 'active=false helmetHold=false' -and $sample -match 'pending=NONE') { return $sample }
            Start-Sleep -Milliseconds 200
        } while ($timer.Elapsed.TotalSeconds -lt 10)
        throw "Endpoint did not settle at $Target : $sample"
    }
    function CheckScale([string]$Graph, [bool]$Visible) {
        $actual = [regex]::Match($Graph, 'transform proxy from root:.* S ([0-9.]+) R')
        if (-not $actual.Success) { throw 'Proxy world scale missing.' }
        $scale = [double]$actual.Groups[1].Value
        if ($Visible) {
            $expected = [regex]::Match($Graph, 'transform computed proxy from root:.* S ([0-9.]+) R')
            if ($Graph -notmatch 'location=stow desiredVisible=true' -or -not $expected.Success -or
                $scale -lt 0.1 -or [Math]::Abs($scale - [double]$expected.Groups[1].Value) -gt 0.001) { throw 'Visible world scale is stale.' }
        } elseif ($Graph -notmatch 'location=stashed desiredVisible=false' -or $scale -gt 0.001) { throw 'Hidden world scale is stale.' }
    }
    Command 'cgf "OSFSettings.SetEnum" "osf.suit-protocol" "animation.automaticStyle" "instant"'
    $styleChanged = $true
    $timer = [Diagnostics.Stopwatch]::StartNew()
    do {
        if ((Read-JsonFile $valuesPath).values['animation.automaticStyle'] -eq 'instant') { break }
        Start-Sleep -Milliseconds 200
    } while ($timer.Elapsed.TotalSeconds -lt 5)
    if ((Read-JsonFile $valuesPath).values['animation.automaticStyle'] -ne 'instant') { throw 'Private instant style was not saved.' }
    Start-Sleep -Seconds 1
    foreach ($case in $cases) {
        $name = "$Sex-instant-$($case.formId)"
        $resultPath = Join-Path $script:Run.path ($name + '.json')
        if (Test-Path -LiteralPath $resultPath) { throw "Existing case evidence: $name" }
        $offset = @(Get-Content -LiteralPath $logPath).Count
        $result = @{case=$case;sex=$Sex;mode='instant';outcome='running';visualReview='pending';cycles=@();started=[DateTimeOffset]::UtcNow.ToString('o')}
        try {
            Command ('player.unequipitem ' + $case.formId)
            Start-Sleep -Milliseconds 250
            Command ('player.additem ' + $case.formId + ' 1')
            Command ('player.equipitem ' + $case.formId)
            Command 'player.setav 000B120B 0'
            Command 'player.setav 000B120D 0'
            Command 'cgf "SuitProtocolNative.ForceReconciliation"'
            Command 'cgf "SuitProtocolNative.SetEnvironmentState" 1'
            $result.baseline = Endpoint 'SEALED'
            $selection = Dump 'Helmet' 'computed proxy from root:'
            if ($selection -notmatch ('diagnostic: helmet ' + $case.formId + ' ') -or
                $selection -notmatch ('model alignment: ' + $case.fit) -or
                $selection -notmatch ('\[HelmetModel\] ARMA .* sex=' + $Sex + ' ')) { throw 'Wrong equipped model/sex/fit.' }
            Command ('player.setangle z ' + $FrontAngle)
            $result.worn = Save-Capture ($name + '-worn')
            $cycleOffset = @(Get-Content -LiteralPath $logPath).Count
            foreach ($cycle in 1..2) {
                Command 'player.setav 000B120B 1'
                $shown = Endpoint 'UNSEALED'
                if ($shown -notmatch 'vanillaHidePreferenceAV=1\.000 ') { throw 'Non-boolean automatic stimulus.' }
                Command ('player.setangle z ' + $StowAngle)
                Start-Sleep -Milliseconds 800
                $shownGraph = Dump 'Helmet' 'computed proxy from root:'
                CheckScale $shownGraph $true
                $capture = Save-Capture ($name + '-hip-' + $cycle)
                Command 'player.setav 000B120B 0'
                $hidden = Endpoint 'SEALED'
                Start-Sleep -Milliseconds 300
                $hiddenGraph = Dump 'Helmet' 'computed proxy from root:'
                CheckScale $hiddenGraph $false
                $result.cycles += @{unsealed=$shown;shownGraph=$shownGraph;hip=$capture;sealed=$hidden;hiddenGraph=$hiddenGraph}
            }
            $cycleLog = (LinesSince $cycleOffset) -join "`n"
            $lines = LinesSince $offset
            $result.sceneStarts = @($cycleLog -split "`n" | Select-String '\[Runtime\] OSF scene').Count
            $result.appearanceCalls = @($lines | Select-String '\[HelmetAppearance\] applied').Count
            $result.errors = @($lines | Select-String '\[E\]|REJECTED|contract rejected|visual creation failed')
            if ($result.sceneStarts -ne 0 -or $result.appearanceCalls -lt 1 -or $result.errors.Count) { throw 'Instant visibility contract failed.' }
            $result.outcome = 'passed'
            Write-Output "$name $($case.editorId): two instant show/hide cycles passed"
        } catch {
            $result.outcome = 'failed'
            $result.error = $_.ToString()
            throw
        } finally {
            $result.finished = [DateTimeOffset]::UtcNow.ToString('o')
            $result.state = Get-GameState
            LinesSince $offset | Set-Content -LiteralPath (Join-Path $script:Run.path ($name + '.log'))
            Write-JsonFile $resultPath $result
        }
    }
} finally {
    try {
        if ($styleChanged) {
            Command ('cgf "OSFSettings.SetEnum" "osf.suit-protocol" "animation.automaticStyle" "' + $oldStyle + '"')
        }
    } finally { $lock.Dispose() }
}
