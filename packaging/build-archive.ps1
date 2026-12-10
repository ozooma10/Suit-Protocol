#requires -Version 7.0
<#
.SYNOPSIS
  Build and verify a clean Suit Protocol release archive.

.DESCRIPTION
  Configures and builds the selected DLL flavor without deploying it, compiles
  the Papyrus API into a temporary clean stage, copies only the release
  allowlist, verifies the staged payload and final ZIP, and prints its SHA-256.
#>
[CmdletBinding()]
param(
    [string] $Version,
    [string] $Tag = '',
    [ValidateSet('releasedbg', 'release')] [string] $DllFlavor = 'releasedbg',
    [switch] $SkipBuild,
    [switch] $IncludePdb,
    [string] $PapyrusCompiler = $env:STARFIELD_PAPYRUS_COMPILER,
    [string] $PapyrusSourceDir = $env:STARFIELD_PAPYRUS_SOURCE,
    [string] $OutDir = "$PSScriptRoot\out"
)

$ErrorActionPreference = 'Stop'
$repo = Split-Path $PSScriptRoot -Parent

function Step([string] $Message) { Write-Host "==> $Message" -ForegroundColor Cyan }
function Die([string] $Message) { throw $Message }
function Copy-Required([string] $Source, [string] $Destination) {
    if (-not (Test-Path -LiteralPath $Source -PathType Leaf)) {
        Die "Required file is missing: $Source"
    }
    $parent = Split-Path $Destination -Parent
    if ($parent) { New-Item -ItemType Directory -Force -Path $parent | Out-Null }
    Copy-Item -LiteralPath $Source -Destination $Destination -Force
}

if (-not $Version) {
    $match = Select-String -Path (Join-Path $repo 'xmake.lua') `
        -Pattern 'set_version\(\s*"([^"]+)"\s*\)' | Select-Object -First 1
    if (-not $match) { Die 'Could not parse set_version(...) from xmake.lua.' }
    $Version = $match.Matches[0].Groups[1].Value
}
$versionLabel = if ($Tag) { "$Version-$Tag" } else { $Version }

if (-not $SkipBuild) {
    if (-not (Get-Command xmake -ErrorAction SilentlyContinue)) { Die 'xmake is not on PATH.' }
    $savedModsPath = $env:XSE_SF_MODS_PATH
    $savedGamePath = $env:XSE_SF_GAME_PATH
    try {
        # A release build must not mutate a live mod-manager or game install.
        $env:XSE_SF_MODS_PATH = ''
        $env:XSE_SF_GAME_PATH = ''
        Push-Location $repo
        try {
            Step "Configuring $DllFlavor (clean release, dev_telemetry=n, profiling=n)"
            xmake f -m $DllFlavor --dev_telemetry=n --profiling=n -o build/revival -P . -y
            if ($LASTEXITCODE -ne 0) { Die 'xmake configure failed.' }
            Step 'Building Suit Protocol'
            xmake -P . -y
            if ($LASTEXITCODE -ne 0) { Die 'xmake build failed.' }
            Step 'Building and running core tests'
            xmake build -P . -y suit-protocol-test
            if ($LASTEXITCODE -ne 0) { Die 'Core test build failed.' }
            xmake run -P . suit-protocol-test
            if ($LASTEXITCODE -ne 0) { Die 'Core tests failed.' }
            Step 'Verifying shipped fit catalog and grip library'
            xmake build -P . -y suit-protocol-fit-check
            if ($LASTEXITCODE -ne 0) { Die 'Fit catalog check build failed.' }
            xmake run -P . suit-protocol-fit-check dist\SFSE\Plugins\SuitProtocol\HelmetFits\60-vanilla-reviewed.json
            if ($LASTEXITCODE -ne 0) { Die 'Fit catalog check failed.' }
            xmake build -P . -y suit-protocol-grip-check
            if ($LASTEXITCODE -ne 0) { Die 'Grip library check build failed.' }
            xmake run -P . suit-protocol-grip-check dist\SFSE\Plugins\SuitProtocol\grip-library.json
            if ($LASTEXITCODE -ne 0) { Die 'Grip library check failed.' }
            xmake run -P . suit-protocol-grip-check dist\SFSE\Plugins\SuitProtocol\grip-library.json --first-person
            if ($LASTEXITCODE -ne 0) { Die 'First-person grip check failed.' }
        } finally {
            Pop-Location
        }
    } finally {
        $env:XSE_SF_MODS_PATH = $savedModsPath
        $env:XSE_SF_GAME_PATH = $savedGamePath
    }
} else {
    Write-Warning 'SkipBuild packages the existing build output. Use only for an already verified candidate.'
}

$dll = Join-Path $repo "build\revival\windows\x64\$DllFlavor\Suit Protocol.dll"
$pdb = [IO.Path]::ChangeExtension($dll, '.pdb')
if (-not (Test-Path -LiteralPath $dll -PathType Leaf)) { Die "DLL not found: $dll" }
$dllAscii = [Text.Encoding]::ASCII.GetString([IO.File]::ReadAllBytes($dll))
if ($dllAscii.Contains('SuitProtocolProfilingBuild')) {
    Die "Refusing to package a profiling build: $dll contains SuitProtocolProfilingBuild."
}

$expectedFileVersion = "$Version.0"
$actualFileVersion = (Get-Item -LiteralPath $dll).VersionInfo.FileVersion
if ($actualFileVersion -ne $expectedFileVersion) {
    Die "DLL version $actualFileVersion does not match package version $expectedFileVersion."
}

$tempRoot = [IO.Path]::GetFullPath([IO.Path]::GetTempPath()).TrimEnd('\') + '\'
$stage = [IO.Path]::GetFullPath((Join-Path $tempRoot "suit-protocol-pkg-$([guid]::NewGuid().ToString('N'))"))


try {
    New-Item -ItemType Directory -Force -Path $stage | Out-Null
    $dist = Join-Path $repo 'dist'

    $distFiles = @(
        'SFSE\Plugins\OSF\Settings\schemas\osf.suit-protocol.json',
        'SFSE\Plugins\SuitProtocol\profiles.example.json',
        'OSF\SuitProtocol\suitprotocol.osf.json',
        'OSF\SuitProtocol\CREDITS.txt',
        'OSF\SuitProtocol\Animations\helmet_head_to_held.af',
        'OSF\SuitProtocol\Animations\helmet_1p_equip.af',
        'OSF\SuitProtocol\Animations\helmet_1p_remove.af',
        'SFSE\Plugins\SuitProtocol\grip-library.json',
        'SFSE\Plugins\SuitProtocol\HelmetFits\60-vanilla-reviewed.json',
        'OSF\SuitProtocol\Animations\helmet_held_to_stow.af',
        'OSF\SuitProtocol\Animations\helmet_stow_to_held.af',
        'OSF\SuitProtocol\Animations\helmet_held_to_stow_tucked.af',
        'OSF\SuitProtocol\Animations\helmet_stow_to_held_tucked.af',
        'OSF\SuitProtocol\Animations\helmet_held_to_head.af',
        'OSF\SuitProtocol\Animations\helmet_hold.af',
        'OSF\SuitProtocol\Animations\helmet_held_to_head_heller.af',
        'OSF\SuitProtocol\Animations\helmet_stowed_to_head.af',
        'OSF\SuitProtocol\Animations\helmet_stowed_to_head_heller.af',
        'OSF\SuitProtocol\Animations\helmet_stowed_to_head_tucked.af',
        'OSF\SuitProtocol\Animations\helmet_stowed_to_head_heller_tucked.af',
        'Sound\OSF\SuitProtocol\helmet_unequip_foley.wav',
        'Sound\OSF\SuitProtocol\helmet_unequip_foley_1p.wav',
        'Sound\OSF\SuitProtocol\helmet_unstow_foley.wav',
        'Sound\OSF\SuitProtocol\helmet_stow_foley.wav',
        'Sound\OSF\SuitProtocol\helmet_unstow_foley_tucked.wav',
        'Sound\OSF\SuitProtocol\helmet_stow_foley_tucked.wav',
        'Sound\OSF\SuitProtocol\helmet_latch_standard.wav',
        'Sound\OSF\SuitProtocol\helmet_latch_heavy.wav',
        'Sound\OSF\SuitProtocol\helmet_latch_sleek.wav',
        'Sound\OSF\SuitProtocol\helmet_gasket_hiss.wav',
        'Sound\OSF\SuitProtocol\helmet_gasket_pop.wav',
        'Sound\OSF\SuitProtocol\helmet_seal_pressurize.wav',
        'Sound\OSF\SuitProtocol\carabiner_rattle_soft.wav',
        'Sound\OSF\SuitProtocol\carabiner_settle_tap.wav',
        'Sound\OSF\SuitProtocol\carabiner_gate_tink.wav',
        'Meshes\SuitProtocol\helmet_carabiner.nif',
        'Geometries\0ba7d170e0826bd2f507\f04ffaf006099642e355.mesh',
        'Geometries\2ba0179c621c7e9c6ecb\ef572a6d44e016f55ec0.mesh',
        'Geometries\b73bbb1652cb778576db\620284d64a5ef4c6d7fa.mesh',
        'Geometries\cb8e271e10ef0eafb987\6bb8fc3412df8834c080.mesh',
        'Geometries\e5b3e7128f7773da80ef\a55c11c40394356642ff.mesh',
        'Meshes\SuitProtocol\collar_vapor_puff.nif',
        'Geometries\8f41f960389c00bc561e\c215ed5c547ee0e354fa.mesh',
        'Geometries\c721dc47c7d08b3f8d38\fbce6c1ad7546cd75934.mesh'
    )

    Step 'Staging the release allowlist'
    Copy-Required $dll (Join-Path $stage 'SFSE\Plugins\Suit Protocol.dll')
    if ($IncludePdb) {
        Copy-Required $pdb (Join-Path $stage 'SFSE\Plugins\Suit Protocol.pdb')
    }

    foreach ($relative in $distFiles) {
        Copy-Required (Join-Path $dist $relative) (Join-Path $stage $relative)
    }

    $docRoot = Join-Path $stage 'SFSE\Plugins\SuitProtocol'
    Copy-Required (Join-Path $PSScriptRoot 'PLAYER_README.md') (Join-Path $docRoot 'README.md')
    foreach ($doc in @('LICENSE', 'THIRD_PARTY.md')) {
        Copy-Required (Join-Path $repo $doc) (Join-Path $docRoot $doc)
    }

    $sourceScript = Join-Path $dist 'Scripts\Source\SuitProtocolNative.psc'
    $stagedSource = Join-Path $stage 'Scripts\Source\SuitProtocolNative.psc'
    Copy-Required $sourceScript $stagedSource

    if (-not $PapyrusCompiler) {
        $PapyrusCompiler = 'C:\Program Files (x86)\Steam\steamapps\common\Starfield\Tools\Papyrus Compiler\PapyrusCompiler.exe'
    }
    if (-not $PapyrusSourceDir) {
        $workspace = Split-Path $repo -Parent
        if ((Split-Path $workspace -Leaf) -eq 'ARCHIVE') { $workspace = Split-Path $workspace -Parent }
        $PapyrusSourceDir = Join-Path $workspace 'PapyrusSource'
    }
    $flags = Join-Path $PapyrusSourceDir 'Starfield_Papyrus_Flags.flg'
    if (-not (Test-Path -LiteralPath $PapyrusCompiler -PathType Leaf)) { Die "Papyrus compiler not found: $PapyrusCompiler" }
    if (-not (Test-Path -LiteralPath $flags -PathType Leaf)) { Die "Papyrus flags not found: $flags" }

    Step 'Compiling the Papyrus native API into the clean stage'
    $scriptOutput = Join-Path $stage 'Scripts'
    & $PapyrusCompiler (Split-Path $sourceScript -Parent) `
        "-i=$(Split-Path $sourceScript -Parent);$PapyrusSourceDir" `
        "-o=$scriptOutput" "-f=$flags" -all
    if ($LASTEXITCODE -ne 0) { Die 'Papyrus compilation failed.' }

    # Check both ends of the listener and query interfaces in the clean stage.
    $requiredPex = [ordered]@{
        SuitProtocolNative         = @('RequestState', 'ToggleManual', 'ToggleHelmetHold', 'ForceReconciliation',
            'DebugDumpProtocol', 'DebugDumpHelmet', 'DebugDumpPerf', 'ReportFollowers', 'ReportFollowerWatch',
            'IsFollowerWatchCurrent')
        SuitProtocolFollowers      = @('Poll', 'ReportFollowers')
        SuitProtocolFollowerEvents = @('Subscribe', 'RefreshWatchedActors', 'OnAliasChanged', 'OnActorValueChanged',
            'ReportFollowerWatch')
    }
    foreach ($scriptName in $requiredPex.Keys) {
        $pex = Join-Path $scriptOutput "$scriptName.pex"
        if (-not (Test-Path -LiteralPath $pex -PathType Leaf)) { Die "Papyrus compiler produced no $scriptName.pex." }
        $pexText = [Text.Encoding]::ASCII.GetString([IO.File]::ReadAllBytes($pex))
        foreach ($name in $requiredPex[$scriptName]) {
            if (-not $pexText.Contains($name)) { Die "Compiled $scriptName.pex is missing '$name'." }
        }
    }

    # Parse the strict scene JSON. Comment-bearing settings/profile files are
    # validated by the core test suite run above using the production parser.
    Get-Content -LiteralPath (Join-Path $stage 'OSF\SuitProtocol\suitprotocol.osf.json') -Raw | ConvertFrom-Json | Out-Null

    New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
    $zip = Join-Path $OutDir "Suit Protocol v$versionLabel.zip"
    if (Test-Path -LiteralPath $zip) { Remove-Item -LiteralPath $zip -Force }

    Step "Compressing $zip"
    Compress-Archive -Path (Join-Path $stage '*') -DestinationPath $zip -CompressionLevel Optimal

    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $expectedEntries = @(Get-ChildItem -LiteralPath $stage -Recurse -File | ForEach-Object {
        [IO.Path]::GetRelativePath($stage, $_.FullName).Replace('\', '/')
    } | Sort-Object)
    $archive = [IO.Compression.ZipFile]::OpenRead($zip)
    try {
        $actualEntries = @($archive.Entries | Where-Object { $_.Name } | ForEach-Object {
            $_.FullName.Replace('\', '/')
        } | Sort-Object)
    } finally {
        $archive.Dispose()
    }
    $difference = @(Compare-Object $expectedEntries $actualEntries)
    if ($difference) { Die "ZIP contents differ from the verified stage: $($difference | Out-String)" }
    $forbidden = @($actualEntries | Where-Object {
        $_ -match '(^|/)sp_hand_|(^|/)sp_grip_|\.spg$|SuitProtocolFirstPerson\.esm$|SPFirstPersonRemoval\.(psc|pex)$|sp_constellation_.*_1p\.(af|afx)$'
    })
    if ($forbidden) { Die "ZIP contains obsolete first-person placeholder artifacts: $($forbidden -join ', ')" }

    $fileCount = $expectedEntries.Count
    $sizeMiB = [Math]::Round((Get-Item -LiteralPath $zip).Length / 1MB, 2)
    $sha256 = (Get-FileHash -LiteralPath $zip -Algorithm SHA256).Hash
    Write-Host ''
    Write-Host 'OK  Suit Protocol release candidate ready' -ForegroundColor Green
    Write-Host "    $zip"
    Write-Host "    $sizeMiB MiB, $fileCount files, DLL $actualFileVersion"
    Write-Host "    SHA256 $sha256"
} finally {
    if (Test-Path -LiteralPath $stage) {
        $resolvedStage = [IO.Path]::GetFullPath($stage)
        if (-not $resolvedStage.StartsWith($tempRoot, [StringComparison]::OrdinalIgnoreCase)) {
            Die "Refusing unsafe cleanup path: $resolvedStage"
        }
        Remove-Item -LiteralPath $resolvedStage -Recurse -Force
    }
}
