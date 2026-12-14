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
. (Join-Path $PSScriptRoot 'Harness.ps1') -FixtureBackend Arrival
Start-SuitCheck -Name 'helmet-visibility' -SourcePath $PSCommandPath
try {
    $cases = @(Get-HelmetCases $caseSource $Sex)

    function Dump([string]$Kind, [string]$EndPattern) {
        if ($Kind -eq 'Protocol') { return Get-Dump }
        $offset = Get-LogMark
        Command ('cgf "SuitProtocolNative.DebugDump' + $Kind + '"')
        Wait-Observed "$Kind dump" { Since $offset } { param($s) $s -match $EndPattern } 8
    }
    function Endpoint([string]$Target) { Wait-PlayerSettled $Target -NoPending }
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
    # Explicit instant requests isolate clone visibility without a player-facing
    # animation-style setting. Automatic animation is covered by Run-HelmetVariants.
    foreach ($case in $cases) {
        $name = "$Sex-instant-$($case.formId)"
        $resultPath = Join-Path $script:Run.path ($name + '.json')
        if (Test-Path -LiteralPath $resultPath) { throw "Existing case evidence: $name" }
        $offset = (Get-LogMark $log)
        $result = @{case=$case;sex=$Sex;mode='instant';outcome='running';visualReview='pending';cycles=@();started=[DateTimeOffset]::UtcNow.ToString('o')}
        try {
            Command ('player.unequipitem ' + $case.formId)
            Start-Sleep -Milliseconds 250
            Command ('player.additem ' + $case.formId + ' 1')
            Command ('player.equipitem ' + $case.formId)
            Command 'player.setav 000B120B 0'
            Command 'player.setav 000B120D 0'
            Command 'cgf "SuitProtocolNative.ForceReconciliation"'
            $null = Wait-Dump 'breathable=true'
            $result.baseline = Endpoint 'SEALED'
            $selection = Dump 'Helmet' 'computed proxy from root:'
            if ($selection -notmatch ('diagnostic: helmet ' + $case.formId + ' ') -or
                $selection -notmatch ('model alignment: ' + $case.fit) -or
                $selection -notmatch ('\[HelmetModel\] ARMA .* sex=' + $Sex + ' ')) { throw 'Wrong equipped model/sex/fit.' }
            Command ('player.setangle z ' + $FrontAngle)
            $result.worn = Save-Capture ($name + '-worn')
            $cycleOffset = (Get-LogMark $log)
            foreach ($cycle in 1..2) {
                Command 'cgf "SuitProtocolNative.RequestState" false 1 true'
                $shown = Endpoint 'UNSEALED'
                Command ('player.setangle z ' + $StowAngle)
                Start-Sleep -Milliseconds 800
                $shownGraph = Dump 'Helmet' 'computed proxy from root:'
                if ($shownGraph -notmatch '\[Presentation 00000014\] visual=UNSEALED .*override=UNSEALED .*vanillaSealed=true') {
                    throw 'Manual request altered vanilla visibility or failed to apply hook override.'
                }
                CheckScale $shownGraph $true
                $capture = Save-Capture ($name + '-hip-' + $cycle)
                Command 'cgf "SuitProtocolNative.RequestState" true 1 true'
                $hidden = Endpoint 'SEALED'
                Start-Sleep -Milliseconds 300
                $hiddenGraph = Dump 'Helmet' 'computed proxy from root:'
                CheckScale $hiddenGraph $false
                $result.cycles += @{unsealed=$shown;shownGraph=$shownGraph;hip=$capture;sealed=$hidden;hiddenGraph=$hiddenGraph}
            }
            $cycleLog = (Since $cycleOffset -Lines) -join "`n"
            $lines = @(Since $offset -Lines)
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
            Since $offset -Lines | Set-Content -LiteralPath (Join-Path $script:Run.path ($name + '.log'))
            Write-JsonFile $resultPath $result
        }
    }
} catch { Set-SuitCheckFailure $_; throw } finally {
    Complete-SuitCheck
}
