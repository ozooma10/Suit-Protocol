#requires -Version 7.4
param([Parameter(Mandatory)][string]$BenchDirectory)
$ErrorActionPreference = 'Stop'
$null = . (Join-Path $PSScriptRoot '../../tools/Test-Companion.ps1') -Action Status -BenchDirectory $BenchDirectory
. (Join-Path $script:HarnessRoot 'scripts/SettingsReleaseEnvironment.ps1')
. (Join-Path $PSScriptRoot 'Harness.ps1') -DefinitionsOnly
Start-SuitCheck -Name 'manual-death-reload' -SourcePath $PSCommandPath -RequireAutomatic

function Assert-ManualHelmet([bool]$Worn, [string]$Label) {
    $target = if ($Worn) { 'SEALED' } else { 'UNSEALED' }
    $state = Wait-PlayerSettled $target -NoPending
    Assert-Test ($state -match 'breathable=true mode=MANUAL') "$Label in breathable air and Manual mode" $state
    $mark = Get-LogMark
    Command 'cgf "SuitProtocolNative.DebugDumpHelmet"'
    $vanilla = !$Worn
    $null = Wait-Observed "$Label overrides opposite vanilla visibility" { Since $mark } {
        param($s) $s -match "\[Presentation 00000014\] visual=$target .*override=$target suitShown=true vanillaSealed=$vanilla "
    } 8
    $expected = if ($Worn) { 'shown=true state=2 location=0' } else { 'shown=false state=0 location=2' }
    $mark = Get-LogMark $script:pap
    Command 'cgf "SuitProtocolDeathTest.Sample"'
    $null = Wait-Observed "$Label alive with the same equipped helmet" { Since $mark $script:pap } {
        param($s) $s -match "\[SuitDeathTest\] dead=false equipped=true $expected"
    } 8
    $null = Save-Capture $Label
}

function Test-DeathReload([bool]$Worn) {
    $label = if ($Worn) { 'worn' } else { 'stowed' }
    $start = Get-LogMark
    Command ("player.setav 000B120B " + [int]$Worn)
    Command ('cgf "SuitProtocolNative.RequestState" ' + $Worn.ToString().ToLowerInvariant() + ' 1 true')
    Assert-ManualHelmet $Worn "$label-before-save"
    $saveMark = Get-LogMark $animation
    Command 'qsave'
    $pattern = "sidecar save '(Quicksave[^']+)\.osf': complete .*callbackFailures=0"
    $written = Wait-Observed "$label quicksave completed" { Since $saveMark $animation } {
        param($s) $s -match $pattern
    } 25
    $slot = [regex]::Match($written, $pattern, 'IgnoreCase').Groups[1].Value
    # The sidecar can finish before Starfield publishes the matching .sfs.
    Wait-CompletedPrivateSave (Assert-ChildPath $script:SaveRoot (Join-Path $script:SaveRoot "$slot.sfs"))
    foreach ($ext in 'sfs','osf') {
        $source = Assert-ChildPath $script:SaveRoot (Join-Path $script:SaveRoot "$slot.$ext")
        $copy = Join-Path $script:Run.path "$label-$slot.$ext"
        Copy-Item -LiteralPath $source -Destination $copy
        Add-Evidence 'save' "$label $ext" (Get-FileHash -LiteralPath $copy | Select-Object Path,Hash)
    }
    # For the reported case the player dies wearing the helmet. For the reverse
    # case this also makes the outgoing state disagree with the saved stow.
    if (!$Worn) {
        Command 'cgf "SuitProtocolNative.RequestState" true 1 true'
        $null = Wait-PlayerSettled SEALED -NoPending
    }
    $papMark = Get-LogMark $script:pap
    Command 'cgf "SuitProtocolDeathTest.WatchDeath"'
    $null = Wait-Observed 'death observer armed while alive' { Since $papMark $script:pap } {
        param($s) $s -match '\[SuitDeathTest\] watching dead=false'
    } 6
    $loadMark = Get-LogMark $animation
    $protocolMark = Get-LogMark
    Command 'player.kill'
    $null = Wait-Observed 'player death observed' { Since $papMark $script:pap } {
        param($s) $s -match '\[SuitDeathTest\] observed dead=true'
    } 15
    $loaded = "sidecar load '" + [regex]::Escape($slot) + "\.osf': parsed .*loaded=[1-9]\d*, .*corrupt=0, callbackFailures=0"
    $null = Wait-Observed "$label death automatically restored $slot" { Since $loadMark $animation } {
        param($s) $s -match $loaded
    } 90
    $null = Wait-Observed 'player helmet reconciled after death' { Since $protocolMark } {
        param($s) $s -match '\[Command\] LoadReconciliation \(helmet=001E2B17 excluded=false integrated=false suitShown=true'
    } 45
    $null = Wait-Cell 0x2B3DA2
    # Give automatic removal time to start if it was incorrectly re-enabled.
    Start-Sleep -Seconds 5
    Assert-ManualHelmet $Worn "$label-after-death"
    Assert-Test ((Since $protocolMark) -notmatch '\[Automatic\] action -> UNSEALED') 'No automatic removal on reload'
    Record "manual-death-reload-$label" $start
}

try {
    $animation = Join-Path $script:Run.logs 'OSF Animation.log'
    $payload = @(Read-JsonFile (Join-Path $script:Run.path 'payload.json'))
    $modules = @((Get-OwnedGame).Modules | Where-Object ModuleName -eq 'Suit Protocol.dll')
    Assert-Test ($modules.Count -eq 1 -and $modules[0].FileName -eq $payload[0].path -and
        (Get-FileHash -LiteralPath $modules[0].FileName).Hash -eq $payload[0].sha256) 'Installed Suit Protocol DLL loaded' $payload[0]
    $fixture = Read-JsonFile (Join-Path $script:Run.path 'fixture.json')
    $owner = Read-JsonFile (Join-Path $script:SaveRoot '.osf-test-harness.json')
    if ($owner.harnessRoot -ne $script:HarnessRoot -or (Split-Path $script:SaveRoot -Leaf) -ne $script:Run.id) {
        throw 'Test save isolation was not confirmed.'
    }
    if ((Get-GameState).cellFormId -ne 0x2B3DA2) { Command 'coc CityCydoniaMainLevel' }
    $null = Wait-Cell 0x2B3DA2
    Command 'cgf "OSFSettings.SetEnum" "osf.suit-protocol" "mode" "manual"'
    Command @('cgf "Game.ForceThirdPerson"','player.setav 000A73F8 1','player.setav 000B120D 0',
        'player.additem 001E2B17 1','player.equipitem 001E2B17')
    $null = Wait-Dump 'breathable=true mode=MANUAL'
    Test-DeathReload $true
    Test-DeathReload $false
    Assert-FixtureUnchanged $fixture
    Record 'source-save-unchanged'
} catch { Set-SuitCheckFailure $_; throw } finally { Complete-SuitCheck }
