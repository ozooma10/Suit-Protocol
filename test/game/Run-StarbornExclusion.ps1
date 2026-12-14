#requires -Version 7.2
param([Parameter(Mandatory)][string]$BenchDirectory)
$ErrorActionPreference = 'Stop'
$null = . (Join-Path $PSScriptRoot '../../tools/Test-Companion.ps1') -Action Status -BenchDirectory $BenchDirectory
. (Join-Path $PSScriptRoot 'Harness.ps1') -DefinitionsOnly

function Read-StarbornEquipment([string]$FormID) {
    $mark = Get-LogMark
    Command 'cgf "SuitProtocolNative.DebugDumpHelmet"'
    Wait-Observed 'equipped Starborn suit and proxy state' { Since $mark } {
        param($s) $s -match "diagnostic: helmet $FormID " -and $s -match 'diagnostic: proxy='
    } 8
}

Start-SuitCheck -Name 'starborn-exclusion' -RequireCell 0x2BE3A9 -SourcePath $PSCommandPath
try {
    foreach ($form in '0012E187','0021C77F') { # Astra and Venator
        Command @("player.additem $form 1", "player.equipitem $form", 'player.setav 000B120D 0')
        $null = Read-StarbornEquipment $form
        $start = Get-LogMark
        foreach ($preference in 0,1) {
            # Built-in helmets can stay visible even with cosmetic hiding enabled.
            # Compare against the game's mask before issuing plugin commands.
            Command "player.setav 000B120B $preference"
            $baseline = Read-StarbornEquipment $form
            if ($baseline -notmatch '\[Presentation 00000014\] visual=\w+ vanillaMask=0x([0-9A-F]+) override=NONE .*excluded=true integrated=true') {
                throw "Missing vanilla presentation for integrated suit $form."
            }
            $mask = $Matches[1]
            $expectedVisual = if ([Convert]::ToUInt32($mask, 16) -band 2) { 'SEALED' } else { 'UNSEALED' }
            Command @('cgf "SuitProtocolNative.ToggleManual"',
                'cgf "SuitProtocolNative.ToggleHelmetHold"', 'cgf "SuitProtocolNative.RequestState" false 0 false',
                'cgf "SuitProtocolNative.RequestState" true 1 true')
            $state = Get-Dump
            $equipment = Read-StarbornEquipment $form
            if ($equipment -notmatch 'diagnostic: proxy=absent location=detached desiredVisible=false' -or
                $equipment -notmatch "\[Presentation 00000014\] visual=$expectedVisual vanillaMask=0x$mask override=NONE .*excluded=true integrated=true" -or
                $state -notmatch 'override=NONE active=false helmetHold=false' -or
                $state -notmatch '\[ProtocolDump\] pending=NONE') {
                throw "Suit Protocol took control of $form with vanilla hide preference $preference."
            }
        }
        $events = Since $start
        if ($events -match '\[Runtime\] OSF scene|\[HelmetAppearance\] applied|\[Proxy\] cloned helmet') {
            throw "Unexpected helmet handling for Starborn suit $form."
        }
        Record "starborn-$form-left-equipped" $start
    }
} catch { Set-SuitCheckFailure $_; throw } finally { Complete-SuitCheck }
