#requires -Version 7.2
# Requires a fresh owned QASmoke arrival session, the Constellation helmet,
# Automatic mode, and the private acceptance helper.
# Actual door activation through the background mailbox; no physical input.
param([ValidateRange(1,30)][double]$ExpectedTimeoutSeconds = 5)
$ErrorActionPreference = 'Stop'
$runner = Join-Path $PSScriptRoot '..\..\tools\Test-Arrival.ps1'
$repo = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..\..'))
$run = Get-Content (Join-Path $repo 'build\arrival-acceptance\run.json') -Raw | ConvertFrom-Json
$logPath = Join-Path ([Environment]::GetFolderPath('MyDocuments')) 'My Games\Starfield\SFSE\Logs\Suit Protocol.log'
$results = [Collections.Generic.List[object]]::new()
$phase = 'setup'
$timeoutText = $ExpectedTimeoutSeconds.ToString('F2', [Globalization.CultureInfo]::InvariantCulture)
Copy-Item -LiteralPath $PSCommandPath -Destination $run.path
function Command([string[]]$Text, [double]$Wait = 0) {
    & $runner -Action Command -Commands $Text -WaitSeconds $Wait | Out-Null
}
function Probe([string]$Name) {
    $old = @(Get-Content -LiteralPath $logPath).Count
    Command @('cgf "SuitProtocolNative.DebugDumpProtocol"')
    $timer = [Diagnostics.Stopwatch]::StartNew()
    do {
        $lines = @(Get-Content -LiteralPath $logPath | Select-Object -Skip $old)
        if ($lines -match 'ship inSpace=.*vanillaHidePreferenceAV') { break }
        Start-Sleep -Milliseconds 50
    } while ($timer.Elapsed.TotalSeconds -lt 3)
    $text = $lines -join "`n"
    if ($text -notmatch '\[ProtocolDump\] state' -or $text -notmatch 'ship inSpace=.*vanillaHidePreferenceAV') {
        throw "Fresh complete protocol observation missing: $Name"
    }
    Add-Content -LiteralPath (Join-Path $run.path 'door-reversal-observations.jsonl') -Value (@{
        at=[DateTimeOffset]::Now.ToString('o'); name=$Name; text=$text
    } | ConvertTo-Json -Compress)
    return $text
}
function Check([string]$Name, [bool]$Passed, [string]$Evidence) {
    $results.Add(@{name=$Name;passed=$Passed;evidence=$Evidence})
    if (!$Passed) { throw "FAILED: $Name" }
    Write-Output "PASS: $Name"
}
function WaitCell([int]$Cell) {
    $timer = [Diagnostics.Stopwatch]::StartNew()
    do {
        $state = & $runner -Action Status | ConvertFrom-Json
        if ($state.loaded -and !$state.snapshotStale -and $state.menus.Count -eq 0 -and $state.cellFormId -eq $Cell) { return }
        Start-Sleep -Milliseconds 100
    } while ($timer.Elapsed.TotalSeconds -lt 45)
    throw "Fresh loaded destination not observed: $Cell"
}
function Endpoint([string]$Name, [string]$State, [string]$Cell) {
    $timer = [Diagnostics.Stopwatch]::StartNew()
    do {
        $sample = Probe $Name
        $passed = $sample -match "phase=$State stable=$State desired=$State visual=$State" -and
            $sample -match 'override=NONE active=false helmetHold=false' -and
            $sample -match '\[ProtocolDump\] active=NONE' -and
            $sample -match '\[ProtocolDump\] pending=NONE' -and
            $sample -match "timeout=$([regex]::Escape($timeoutText))s" -and
            $sample -match 'fallbacks=0 fitted=true' -and $sample -match "cell=$Cell " -and
            $sample -match "vanillaHidePreferenceAV=1.000 visual=$State policy=$State.*forceHide=false"
        if ($passed) { break }
        Start-Sleep -Milliseconds 300
    } while ($timer.Elapsed.TotalSeconds -lt 16)
    Check $Name $passed $sample
}
try {
    $state = & $runner -Action Status | ConvertFrom-Json
    if (!$state.loaded -or $state.snapshotStale -or $state.cellFormId -ne 0x2BE3A9) {
        throw 'A fresh QASmoke fixture is required.'
    }
    Command @('cgf "Game.ForceThirdPerson"','player.setav ActorShouldHideSpacesuitHelmetCosmeticBreathable_AV 1',
        'player.additem 000476C4 1','player.equipitem 000476C4','coc CityCydoniaMainLevel')
    WaitCell 0x2B3DA2
    Endpoint 'Prepared indoor unsealed endpoint' 'UNSEALED' '002B3DA2'
    $phase = 'exterior setup'
    Command @('002B3BC7.activate player')
    WaitCell 0x2C7792
    Endpoint 'Actual exit seals outside' 'SEALED' '002C7792'
    Command @('cgf "SuitProtocolAcceptance.DrawWeapon"') 1.5
    $sample = Probe 'armed-exterior'
    Check 'Drawn weapon observed outside' ($sample -match 'blocker=WEAPON_DRAWN' -and $sample -match 'visual=SEALED' -and $sample -match 'cell=002C7792 ') $sample

    $phase = 'armed arrival and immediate reversal'
    Command @('002DC7E0.activate player')
    WaitCell 0x2B3DA2
    # Native cell arrival precedes the end of FaderMenu. Wait for the weapon
    # blocker to become observable; the production timeout is suspended during
    # that fade, so this does not spend the five-second gameplay wait.
    $arrivalTimer = [Diagnostics.Stopwatch]::StartNew()
    do {
        $sample = Probe 'armed-arrival-pending'
        if ($sample -match 'deferral=WEAPON_DRAWN') { break }
        if ($sample -notmatch 'deferral=LOADING') { break }
        Start-Sleep -Milliseconds 100
    } while ($arrivalTimer.Elapsed.TotalSeconds -lt 8)
    Check 'Natural indoor arrival defers removal' ($sample -match 'phase=SEALED.*desired=UNSEALED.*visual=SEALED.*active=false' -and
        $sample -match 'pending target=UNSEALED' -and $sample -match 'deferral=WEAPON_DRAWN' -and
        $sample -match 'fallbacks=0' -and $sample -match 'cell=002B3DA2 ') $sample
    # Do not spend the deferral window on a capture or a fixed delay.
    $returnLogStart = @(Get-Content -LiteralPath $logPath).Count
    $returnStarted = [DateTimeOffset]::Now
    Command @('002B3BC7.activate player')
    WaitCell 0x2C7792
    Endpoint 'Returning outside clears pending removal' 'SEALED' '002C7792'
    $returnLog = @(Get-Content -LiteralPath $logPath | Select-Object -Skip $returnLogStart) -join "`n"
    $returnSeconds = ([DateTimeOffset]::Now - $returnStarted).TotalSeconds
    Check 'Door transit suspends the pending timeout' ($returnLog -match 'motion waiting for a clean moment: LOADING' -and
        $returnLog -notmatch 'used the vanilla instant swap' -and
        $returnLog -notmatch 'helmet presentation -> UNSEALED') $returnLog
    @{elapsedSeconds=$returnSeconds; timeoutSeconds=$ExpectedTimeoutSeconds; log=$returnLog} |
        ConvertTo-Json | Set-Content (Join-Path $run.path 'door-return-transit.json')

    $phase = 'late-scene rejection'
    Command @('cgf "SuitProtocolAcceptance.HolsterWeapon"') 0.7
    Endpoint 'Holstering outside keeps helmet sealed' 'SEALED' '002C7792'
    Start-Sleep -Seconds ([int][Math]::Ceiling($ExpectedTimeoutSeconds) + 1)
    Endpoint 'No stale removal after original timeout' 'SEALED' '002C7792'
    & $runner -Action Capture -Name door-reversal-exterior

    $phase = 'normal re-entry'
    Command @('002DC7E0.activate player')
    WaitCell 0x2B3DA2
    Endpoint 'Re-entry after reversal completes removal' 'UNSEALED' '002B3DA2'
    Command @('cgf "SuitProtocolNative.DebugDumpHelmet"')
    & $runner -Action Capture -Name door-reversal-final-interior
    $phase = 'complete'
} finally {
    @{phase=$phase; passed=($phase -eq 'complete'); cases=@($results.ToArray());
      input='background console mailbox only'; doors=@('002B3BC7','002DC7E0'); timeoutSeconds=$ExpectedTimeoutSeconds;
      policyStimulus='actual door transitions; hiding preference unchanged during traversal';
      excluded=@('walking/sprinting input','continuous flicker and motion quality','ship ramps','physical hotkey dispatch','graceful quit')
    } | ConvertTo-Json -Depth 8 | Set-Content (Join-Path $run.path 'door-reversal-results.json')
}
