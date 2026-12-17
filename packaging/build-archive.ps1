#requires -Version 7.4
<#
.SYNOPSIS
  Build, test and zip a Suit Protocol release into packaging/out. Never deploys.
#>
param(
    [string] $Tag,
    [switch] $IncludePdb,
    [string] $PapyrusCompiler = ($env:STARFIELD_PAPYRUS_COMPILER ?? 'C:\Program Files (x86)\Steam\steamapps\common\Starfield\Tools\Papyrus Compiler\PapyrusCompiler.exe'),
    [string] $PapyrusSourceDir = ($env:STARFIELD_PAPYRUS_SOURCE ?? "$PSScriptRoot\..\..\PapyrusSource")
)

$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $true
$repo = Split-Path $PSScriptRoot -Parent
$dist = Join-Path $repo 'dist'

# Every shipped dist file. Papyrus scripts are compiled into the stage below.
$distFiles = @(
    'SFSE\Plugins\OSF\Settings\schemas\osf.suit-protocol.json'
    'SFSE\Plugins\SuitProtocol\profiles.example.json'
    'SFSE\Plugins\SuitProtocol\grip-library.bin'
    'SFSE\Plugins\SuitProtocol\HelmetFits\60-vanilla-reviewed.json'
    'SFSE\Plugins\SuitProtocol\HipFits.json'
    'OSF\SuitProtocol\suitprotocol.osf.json'
    'OSF\SuitProtocol\Animations\helmet_1p_equip.af'
    'OSF\SuitProtocol\Animations\helmet_1p_remove.af'
    'OSF\SuitProtocol\Animations\helmet_head_to_held.af'
    'OSF\SuitProtocol\Animations\helmet_held_to_head.af'
    'OSF\SuitProtocol\Animations\helmet_held_to_head_heller.af'
    'OSF\SuitProtocol\Animations\helmet_held_to_stow.af'
    'OSF\SuitProtocol\Animations\helmet_held_to_stow_tucked.af'
    'OSF\SuitProtocol\Animations\helmet_hold.af'
    'OSF\SuitProtocol\Animations\helmet_stow_to_held.af'
    'OSF\SuitProtocol\Animations\helmet_stow_to_held_tucked.af'
    'OSF\SuitProtocol\Animations\helmet_stowed_to_head.af'
    'OSF\SuitProtocol\Animations\helmet_stowed_to_head_heller.af'
    'OSF\SuitProtocol\Animations\helmet_stowed_to_head_heller_tucked.af'
    'OSF\SuitProtocol\Animations\helmet_stowed_to_head_tucked.af'
    'Sound\OSF\SuitProtocol\helmet_stow_foley.wav'
    'Sound\OSF\SuitProtocol\helmet_stow_foley_tucked.wav'
    'Sound\OSF\SuitProtocol\helmet_unequip_foley.wav'
    'Sound\OSF\SuitProtocol\helmet_unequip_foley_1p.wav'
    'Sound\OSF\SuitProtocol\helmet_unstow_foley.wav'
    'Sound\OSF\SuitProtocol\helmet_unstow_foley_tucked.wav'
    'Meshes\SuitProtocol\helmet_carabiner.nif'
    'Geometries\8d3037a193c31b44b803\f04ffaf006099642e355.mesh'
    'Geometries\cbf2603b15b525676b22\6bb8fc3412df8834c080.mesh'
    'Geometries\ea5ce08b44ecfc408604\a55c11c40394356642ff.mesh'
    'Geometries\f8a042553ac3cfab4109\620284d64a5ef4c6d7fa.mesh'
    'Scripts\Source\SuitProtocolFollowers.psc'
    'Scripts\Source\SuitProtocolNative.psc'
)

$stage = Join-Path ([IO.Path]::GetTempPath()) "suit-protocol-$([guid]::NewGuid())"
function Add-ToStage([string] $Source, [string] $Relative) {
    $target = Join-Path $stage $Relative
    New-Item -ItemType Directory -Force (Split-Path $target) | Out-Null
    Copy-Item -LiteralPath $Source $target
}

$savedConfigDir = $env:XMAKE_CONFIGDIR
Push-Location $repo
try {
    # Release options stay out of the development configuration in .xmake.
    $env:XMAKE_CONFIGDIR = Join-Path $repo 'build\release'
    xmake f -y -m releasedbg -o build/release --dev_telemetry=n --profiling=n --hotpatch=n
    xmake build -y 'Suit Protocol'
    xmake test -y

    $dll = Join-Path $repo 'build\release\windows\x64\releasedbg\Suit Protocol.dll'
    Add-ToStage $dll 'SFSE\Plugins\Suit Protocol.dll'
    foreach ($movie in 'SuitProtocolHelmetFitMenu.swf','SuitProtocolHelmetFitMenu_LRG.swf') {
        Add-ToStage (Join-Path (Split-Path $dll) $movie) "Interface\$movie"
    }
    if ($IncludePdb) { Add-ToStage ([IO.Path]::ChangeExtension($dll, 'pdb')) 'SFSE\Plugins\Suit Protocol.pdb' }
    foreach ($file in $distFiles) { Add-ToStage (Join-Path $dist $file) $file }
    Add-ToStage "$repo\README.md" 'SFSE\Plugins\SuitProtocol\README.md'
    Add-ToStage "$repo\CHANGELOG.md" 'SFSE\Plugins\SuitProtocol\CHANGELOG.md'
    Add-ToStage "$repo\LICENSE" 'SFSE\Plugins\SuitProtocol\LICENSE'

    $scripts = Join-Path $dist 'Scripts\Source'
    $papyrusBase = (Resolve-Path $PapyrusSourceDir).Path
    # The compiler also scans its working directory, where build/ has over-long paths.
    Push-Location $scripts
    try {
        & $PapyrusCompiler $scripts "-i=$scripts;$papyrusBase" "-o=$stage\Scripts" "-f=$papyrusBase\Starfield_Papyrus_Flags.flg" -all
    } finally { Pop-Location }

    $version = (Get-Item -LiteralPath $dll).VersionInfo.FileVersion -replace '\.0$'
    if ($Tag) { $version += "-$Tag" }
    $zip = Join-Path (New-Item -ItemType Directory -Force "$PSScriptRoot\out") "Suit Protocol v$version.zip"
    Compress-Archive -Path "$stage\*" -DestinationPath $zip -Force
    Get-FileHash -LiteralPath $zip | Format-List Path, Hash
} finally {
    Pop-Location
    $env:XMAKE_CONFIGDIR = $savedConfigDir
    if (Test-Path -LiteralPath $stage) { Remove-Item -LiteralPath $stage -Recurse -Force }
}
