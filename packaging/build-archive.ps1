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
    [switch] $SkipRouteParity,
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
        -Pattern 'local\s+project_version\s*=\s*"([^"]+)"' | Select-Object -First 1
    if (-not $match) { Die 'Could not parse project_version from xmake.lua.' }
    $Version = $match.Matches[0].Groups[1].Value
}
$versionLabel = if ($Tag) { "$Version-$Tag" } else { $Version }

$routeRegenerator = Join-Path $repo 'authoring\regenerate.ps1'
if (-not (Test-Path -LiteralPath $routeRegenerator -PathType Leaf)) {
    Die "Route regeneration wrapper is missing: $routeRegenerator"
}
if (-not $SkipRouteParity) {
    Step 'Checking generated helmet route contract'
    & $routeRegenerator -Check
} else {
    Write-Warning 'Skipping generated route parity by explicit request.'
}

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
            Step "Configuring $DllFlavor"
            xmake f -m $DllFlavor -P . -y
            if ($LASTEXITCODE -ne 0) { Die 'xmake configure failed.' }
            Step 'Building Suit Protocol'
            xmake -P . -y
            if ($LASTEXITCODE -ne 0) { Die 'xmake build failed.' }
            Step 'Building and running core tests'
            xmake build -P . -y suit-protocol-test
            if ($LASTEXITCODE -ne 0) { Die 'Core test build failed.' }
            xmake run -P . suit-protocol-test
            if ($LASTEXITCODE -ne 0) { Die 'Core tests failed.' }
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

$dll = Join-Path $repo "build\windows\x64\$DllFlavor\Suit Protocol.dll"
$pdb = [IO.Path]::ChangeExtension($dll, '.pdb')
if (-not (Test-Path -LiteralPath $dll -PathType Leaf)) { Die "DLL not found: $dll" }

$expectedFileVersion = "$Version.0"
$actualFileVersion = (Get-Item -LiteralPath $dll).VersionInfo.FileVersion
if ($actualFileVersion -ne $expectedFileVersion) {
    Die "DLL version $actualFileVersion does not match package version $expectedFileVersion."
}

$tempRoot = [IO.Path]::GetFullPath([IO.Path]::GetTempPath()).TrimEnd('\') + '\'
$stage = [IO.Path]::GetFullPath((Join-Path $tempRoot "suit-protocol-pkg-$([guid]::NewGuid().ToString('N'))"))
if (-not $stage.StartsWith($tempRoot, [StringComparison]::OrdinalIgnoreCase)) {
    Die "Refusing unsafe stage path: $stage"
}

try {
    New-Item -ItemType Directory -Force -Path $stage | Out-Null
    $dist = Join-Path $repo 'dist'

    $distFiles = @(
        'SFSE\Plugins\SuitProtocol\settings.json',
        'SFSE\Plugins\SuitProtocol\profiles.json',
        'SFSE\Plugins\SuitProtocol\profiles.example.json',
        'OSF\SuitProtocol\suitprotocol.routes.osf.json',
        'OSF\SuitProtocol\CREDITS.txt',
        'OSF\SuitProtocol\Animations\helmet_head_to_held.af',
        'OSF\SuitProtocol\Animations\helmet_held_to_stow.af',
        'OSF\SuitProtocol\Animations\helmet_stow_to_held.af',
        'OSF\SuitProtocol\Animations\helmet_held_to_head.af',
        'OSF\SuitProtocol\Animations\helmet_hold.af',
        'Sound\OSF\SuitProtocol\seal.wav',
        'Sound\OSF\SuitProtocol\unseal.wav'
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
    foreach ($doc in @('README.md', 'LICENSE', 'THIRD_PARTY.md')) {
        Copy-Required (Join-Path $repo $doc) (Join-Path $docRoot $doc)
    }

    $sourceScript = Join-Path $dist 'Scripts\Source\SuitProtocolNative.psc'
    $stagedSource = Join-Path $stage 'Scripts\Source\SuitProtocolNative.psc'
    Copy-Required $sourceScript $stagedSource

    if (-not $PapyrusCompiler) {
        $PapyrusCompiler = 'C:\Program Files (x86)\Steam\steamapps\common\Starfield\Tools\Papyrus Compiler\PapyrusCompiler.exe'
    }
    if (-not $PapyrusSourceDir) {
        $PapyrusSourceDir = Join-Path (Split-Path $repo -Parent) 'PapyrusSource'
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

    $pex = Join-Path $scriptOutput 'SuitProtocolNative.pex'
    if (-not (Test-Path -LiteralPath $pex -PathType Leaf)) { Die 'Papyrus compiler produced no SuitProtocolNative.pex.' }
    $pexText = [Text.Encoding]::ASCII.GetString([IO.File]::ReadAllBytes($pex))
    foreach ($native in @('RequestState', 'ToggleManual', 'ToggleHelmetHold', 'SetEnvironmentState', 'DebugDumpProtocol', 'DebugDumpPerf')) {
        if (-not $pexText.Contains($native)) { Die "Compiled PEX is missing native '$native'." }
    }

    # Parse the strict scene JSON. Comment-bearing settings/profile files are
    # validated by the core test suite run above using the production parser.
    Get-Content -LiteralPath (Join-Path $stage 'OSF\SuitProtocol\suitprotocol.routes.osf.json') -Raw | ConvertFrom-Json | Out-Null

    $required = @(
        'SFSE\Plugins\Suit Protocol.dll',
        'SFSE\Plugins\SuitProtocol\README.md',
        'SFSE\Plugins\SuitProtocol\LICENSE',
        'SFSE\Plugins\SuitProtocol\THIRD_PARTY.md',
        'Scripts\SuitProtocolNative.pex',
        'Scripts\Source\SuitProtocolNative.psc'
    ) + $distFiles
    $missing = $required | Where-Object { -not (Test-Path -LiteralPath (Join-Path $stage $_) -PathType Leaf) }
    if ($missing) { Die ("Staged payload is missing:`n  " + ($missing -join "`n  ")) }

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
