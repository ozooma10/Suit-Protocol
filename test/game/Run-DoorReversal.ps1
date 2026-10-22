#requires -Version 7.2
# Requires a fresh owned QASmoke arrival session, the Constellation helmet,
# Automatic mode, and the private acceptance helper.
# Actual door activation through the background mailbox; no physical input.
param([ValidateRange(1,30)][double]$ExpectedTimeoutSeconds = 5)
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'Harness.ps1') -FixtureBackend Arrival
$results = [Collections.Generic.List[object]]::new()
$phase = 'setup'
$timeoutText = $ExpectedTimeoutSeconds.ToString('F2', [Globalization.CultureInfo]::InvariantCulture)

function Probe([string]$Name) { $text = Get-Dump; Write-SuitObservation $Name $text; $text }
function Check([string]$Name, [bool]$Passed, [string]$Evidence) {
    $results.Add(@{name=$Name;passed=$Passed;evidence=$Evidence})
    Assert-SuitObservation $Name $Passed $Evidence
}
function WaitCell([uint32]$Cell) { $null = Wait-Cell $Cell }
function Endpoint([string]$Name, [string]$State, [string]$Cell) {
    $sample = Wait-Observed $Name { Get-Dump } {
        param($s) $s -match "phase=$State stable=$State desired=$State visual=$State" -and
            $s -match 'override=NONE active=false helmetHold=false' -and
            $s -match '\[ProtocolDump\] active=NONE' -and
            $s -match '\[ProtocolDump\] pending=NONE' -and
            $s -match "timeout=$([regex]::Escape($timeoutText))s" -and
            $s -match 'fallbacks=0 fitted=true' -and $s -match "cell=$Cell " -and
            $s -match "vanillaHidePreferenceAV=1.000 visual=$State policy=$State.*forceHide=false"
    } 16
    Check $Name $true $sample
}
Start-SuitCheck -Name 'door-reversal-results' -SourcePath $PSCommandPath -RequireCell 0x2BE3A9
try {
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
    $returnLogStart = (Get-LogMark $log)
    $returnStarted = [DateTimeOffset]::Now
    Command @('002B3BC7.activate player')
    WaitCell 0x2C7792
    Endpoint 'Returning outside clears pending removal' 'SEALED' '002C7792'
    $returnLog = (Since $returnLogStart -File $log)
    $returnSeconds = ([DateTimeOffset]::Now - $returnStarted).TotalSeconds
    Check 'Door transit suspends the pending timeout' ($returnLog -match 'motion waiting for a clean moment: LOADING' -and
        $returnLog -notmatch 'used the vanilla instant swap' -and
        $returnLog -notmatch 'helmet presentation -> UNSEALED') $returnLog
    @{elapsedSeconds=$returnSeconds; timeoutSeconds=$ExpectedTimeoutSeconds; log=$returnLog} |
        ConvertTo-Json | Set-Content (Join-Path $script:Run.path 'door-return-transit.json')

    $phase = 'late-scene rejection'
    Command @('cgf "SuitProtocolAcceptance.HolsterWeapon"') 0.7
    Endpoint 'Holstering outside keeps helmet sealed' 'SEALED' '002C7792'
    Start-Sleep -Seconds ([int][Math]::Ceiling($ExpectedTimeoutSeconds) + 1)
    Endpoint 'No stale removal after original timeout' 'SEALED' '002C7792'
    $null = Save-Capture 'door-reversal-exterior'

    $phase = 'normal re-entry'
    Command @('002DC7E0.activate player')
    WaitCell 0x2B3DA2
    Endpoint 'Re-entry after reversal completes removal' 'UNSEALED' '002B3DA2'
    Command @('cgf "SuitProtocolNative.DebugDumpHelmet"')
    $null = Save-Capture 'door-reversal-final-interior'
    $phase = 'complete'
} catch { Set-SuitCheckFailure $_; throw } finally {
    Complete-SuitCheck -Cleanup {
    $script:SuitCheck.Result.scenario = @{phase=$phase; passed=($phase -eq 'complete'); cases=@($results.ToArray());
      input='background console mailbox only'; doors=@('002B3BC7','002DC7E0'); timeoutSeconds=$ExpectedTimeoutSeconds;
      policyStimulus='actual door transitions; hiding preference unchanged during traversal';
      excluded=@('walking/sprinting input','continuous flicker and motion quality','ship ramps','physical hotkey dispatch','graceful quit')
    }
    }
}
