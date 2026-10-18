#requires -Version 7.2
# Run after the female comparison in the owned disposable arrival session.
param([switch]$SaveLoadOnly, [string]$ExistingSave)
$ErrorActionPreference = 'Stop'
. 'C:\Modding\Starfield\OSF Test Harness\scripts\Common.ps1'
$repo = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..\..'))
$script:StateRoot = Join-Path $repo 'build\arrival-acceptance\state'
$script:Run = Read-JsonFile (Join-Path $repo 'build\arrival-acceptance\run.json')
$log = Join-Path $script:GameDocuments 'SFSE\Logs\Suit Protocol.log'
$guard = [IO.File]::Open((Join-Path $script:HarnessRoot 'state\runner.lock'), [IO.FileMode]::OpenOrCreate, [IO.FileAccess]::ReadWrite, [IO.FileShare]::None)
function Command([string]$Text) { $null = Invoke-ConsoleCommand $Text }
function Lines([int]$Skip) { (Get-Content -LiteralPath $log | Select-Object -Skip $Skip) -join "`n" }
function WaitLog([int]$Skip, [string]$Pattern, [string]$Label) {
    Wait-Observed $Label { Lines $Skip } {param($s) $s -match $Pattern} 25
}
function Rest() {
    $null = Wait-Observed 'clean protocol endpoint' {
        $n = @(Get-Content -LiteralPath $log).Count
        Command 'cgf "SuitProtocolNative.DebugDumpProtocol"'
        Start-Sleep -Milliseconds 200
        Lines $n
    } {param($s) $s -match 'active=false helmetHold=false' -and $s -match '\[ProtocolDump\] pending=NONE'} 25
}
try {
    Copy-Item -LiteralPath $PSCommandPath -Destination (Join-Path $script:Run.path $(if($ExistingSave){'Run-HairCompressionRecovery-load-existing.ps1'}elseif($SaveLoadOnly){'Run-HairCompressionRecovery-save-load.ps1'}else{'Run-HairCompressionRecovery.ps1'}))
    Rest
    $source = Join-Path $repo 'dist\OSF\SuitProtocol\suitprotocol.osf.json'
    $target = Join-Path $script:ModRoot 'Suit Protocol Arrival - Harness\OSF\SuitProtocol\suitprotocol.osf.json'
    Copy-Item -LiteralPath $source -Destination $target -Force
    Command 'cgf "OSF.ReloadPacks"'
    Start-Sleep -Seconds 1

    if (!$SaveLoadOnly) {
    # Replace Viking Braids with Dreadlocks while compression is already applied.
    $skip = @(Get-Content -LiteralPath $log).Count
    Command 'player.setav ActorShouldHideSpacesuitHelmetCosmeticBreathable_AV 0'
    $null = WaitLog $skip 'native readback: [1-9][0-9]* applications' 'compression before head-part replacement'
    Command 'player.cf "Actor.ChangeHeadPart" 0012FDE2'
    $text = WaitLog $skip 'native restore acknowledged' 'replacement restores compression'
    $ids = @([regex]::Matches($text, 'bound live face data ([0-9A-F]+)') | ForEach-Object {$_.Groups[1].Value} | Select-Object -Unique)
    Assert-Test ($ids.Count -ge 2) 'rebinds to replacement face data while active' $ids
    Set-Content -LiteralPath (Join-Path $script:Run.path 'hair-replacement.log') -Value $text
    Rest

    # Interrupt removal after the morph cue and observe native restoration.
    $skip = @(Get-Content -LiteralPath $log).Count
    Command 'cgf "SuitProtocolNative.ToggleManual"'
    $null = WaitLog $skip '\[HairCompression\] cue target 1.00 over 0.00' 'compression before interruption'
    Command 'cgf "SuitProtocolNative.Interrupt" 0 false'
    $text = WaitLog $skip 'native restore acknowledged' 'interruption restores compression'
    Assert-Test ($text -match '\[Papyrus\] Interrupt\(reason 0, force false\)' -and $text -match '\[HairCompression\] cue target 0.00') 'interruption released the active morph'
    Set-Content -LiteralPath (Join-Path $script:Run.path 'hair-interruption.log') -Value $text
    Rest
    Save-Capture 'hair-interruption-restored'
    }

    # Save during equip, then load that exact private save while the scene runs.
    $skip = @(Get-Content -LiteralPath $log).Count
    Command 'cgf "SuitProtocolNative.ToggleManual"'
    $null = WaitLog $skip 'native readback: [1-9][0-9]* applications' 'compression before save'
    $saveName = $ExistingSave
    if (!$saveName) {
        $saveName = 'SPHairCompression_' + ([DateTime]::UtcNow.ToString('HHmmss'))
        $savedAfter = [DateTime]::UtcNow
        Command "save $saveName"
        $save = Wait-Observed 'fresh private save written' {
            Get-ChildItem -LiteralPath $script:Run.saveDirectory -File -Filter '*.sfs' | Where-Object {$_.LastWriteTimeUtc -ge $savedAfter} | Sort-Object LastWriteTimeUtc -Descending | Select-Object -First 1
        } {param($s) $null -ne $s} 15
    } else {
        if ($saveName -notmatch '^SPHairCompression_[0-9]+$') {throw 'Expected an owned hair test save name'}
        $save = Get-Item -LiteralPath (Join-Path $script:Run.saveDirectory "$saveName.sfs")
    }
    Write-JsonFile (Join-Path $script:Run.path 'hair-save.json') @{commandName=$saveName;files=@($save | Select-Object FullName,Length,LastWriteTimeUtc)}
    $loadSkip = @(Get-Content -LiteralPath $log).Count
    Command "load $saveName"
    $null = WaitLog $loadSkip '\[Command\] LoadReconciliation' 'new-world reconciliation observed'
    $null = Wait-Observed 'fresh gameplay after load' {Get-GameState} {param($s) $s.loaded -and !$s.snapshotStale -and $s.menus.Count -eq 0} 40
    Rest
    Save-Capture 'hair-load-restored'
    $postLoad = @(Get-Content -LiteralPath $log).Count
    Command 'cgf "SuitProtocolNative.ToggleManual"'
    $null = WaitLog $postLoad 'bound live face data' 'post-load scene binds current face data'
    $text = WaitLog $postLoad 'native restore acknowledged' 'post-load cycle restores compression'
    Assert-Test ($text -match 'native readback: [1-9][0-9]* applications') 'native morph producer works after load'
    Rest
    Command 'cgf "SuitProtocolNative.DebugDumpHelmet"'
    Command 'cgf "SuitProtocolNative.DebugDumpPerf"'
    Set-Content -LiteralPath (Join-Path $script:Run.path 'hair-save-load.log') -Value (Lines $skip)
    Save-Capture 'hair-final-restored'
} finally { $guard.Dispose() }
