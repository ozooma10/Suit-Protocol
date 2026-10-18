#requires -Version 7.2
# Requires a loaded, owned Test-Arrival disposable session. Background only.
# Run male first, then -Female once; -NoFade reloads a private scene copy.
param([string]$Name = 'male', [switch]$Female, [switch]$NoFade)
$ErrorActionPreference = 'Stop'
. 'C:\Modding\Starfield\OSF Test Harness\scripts\Common.ps1'
$repo = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..\..'))
$script:StateRoot = Join-Path $repo 'build\arrival-acceptance\state'
$script:Run = Read-JsonFile (Join-Path $repo 'build\arrival-acceptance\run.json')
$log = Join-Path $script:GameDocuments 'SFSE\Logs\Suit Protocol.log'
$guard = [IO.File]::Open((Join-Path $script:HarnessRoot 'state\runner.lock'), [IO.FileMode]::OpenOrCreate, [IO.FileAccess]::ReadWrite, [IO.FileShare]::None)
function Command([string]$Text) { $null = Invoke-ConsoleCommand $Text }
function Lines([int]$Skip) { (Get-Content -LiteralPath $log | Select-Object -Skip $Skip) -join "`n" }
function Endpoint([string]$State) {
    $null = Wait-Observed "$Name endpoint $State" {
        $skip = @(Get-Content -LiteralPath $log).Count
        Command 'cgf "SuitProtocolNative.DebugDumpProtocol"'
        Start-Sleep -Milliseconds 200
        Lines $skip
    } { param($text)
        $text -match "phase=$State stable=$State" -and
        $text -match 'active=false helmetHold=false' -and
        $text -match '\[ProtocolDump\] pending=NONE'
    } 25
}
try {
    Copy-Item -LiteralPath $PSCommandPath -Destination (Join-Path $script:Run.path "$Name-scenario.ps1")
    $null = Get-GameState
    Command 'cgf "Game.ForceThirdPerson"'
    Command 'player.setav ActorShouldHideSpacesuitHelmetCosmeticBreathable_AV 1'
    Endpoint 'UNSEALED'
    if ($Female) {
        Command 'player.sexchange'
        Command 'player.cf "Actor.ChangeHeadPart" 0012F270'
        Start-Sleep -Seconds 2
    }
    if ($NoFade) {
        $source = Join-Path $repo 'build\hair-compress-probe\scene-nofade\OSF\SuitProtocol\suitprotocol.osf.json'
        $target = Join-Path $script:ModRoot 'Suit Protocol Arrival - Harness\OSF\SuitProtocol\suitprotocol.osf.json'
        Copy-Item -LiteralPath $source -Destination $target -Force
        Write-JsonFile (Join-Path $script:Run.path "$Name-scene.json") @{source=$source;destination=$target;sha256=(Get-FileHash -LiteralPath $target).Hash}
        Command 'cgf "OSF.ReloadPacks"'
        Start-Sleep -Seconds 1
    }
    foreach ($direction in @('equip', 'removal')) {
        $skip = @(Get-Content -LiteralPath $log).Count
        $value = if ($direction -eq 'equip') {0} else {1}
        Command "player.setav ActorShouldHideSpacesuitHelmetCosmeticBreathable_AV $value"
        $null = Wait-Observed "$Name compression starts $direction" { Lines $skip } {param($text) $text -match '\[HairCompression\] cue target'} 15
        $state = Get-GameState
        Assert-Test (!$state.snapshotStale) "$Name fresh native state before burst"
        $capture = Invoke-Input 'capture' @('--path',(Join-Path $script:Run.path "$Name-$direction.png"),'--frames','28','--interval-ms','80','--timeout-ms','20000')
        Write-JsonFile (Join-Path $script:Run.path "$Name-$direction-capture.json") $capture
        Assert-Test $capture.completed "$Name $direction completed capture"
        $text = Wait-Observed "$Name $direction native restoration" { Lines $skip } {param($text) $text -match 'native restore acknowledged'} 20
        Assert-Test ($text -match 'native readback: [1-9][0-9]* applications') "$Name $direction native producer ran"
        if ($NoFade) { Assert-Test ($text -notmatch '\[HairFade\] fade ') "$Name $direction has no opacity fade" }
        Set-Content -LiteralPath (Join-Path $script:Run.path "$Name-$direction.log") -Value $text
        Endpoint $(if ($direction -eq 'equip') {'SEALED'} else {'UNSEALED'})
    }
    Save-Capture "$Name-restored"
} finally { $guard.Dispose() }
