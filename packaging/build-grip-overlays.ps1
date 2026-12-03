#requires -Version 7.0
[CmdletBinding()]
param(
    [string]$OutDir,
    [string]$BinaryDir,
    [string]$StudioRoomDir,
    [string]$StudioReviewDir
)

$ErrorActionPreference = 'Stop'
$repo = Split-Path $PSScriptRoot -Parent
if (!$OutDir) { $OutDir = Join-Path $repo 'build/shared-helmet-grips' }
if (!$BinaryDir) { $BinaryDir = Join-Path $repo 'build/revival/windows/x64/releasedbg' }
if (!$StudioRoomDir) { $StudioRoomDir = Join-Path $repo 'test/game/helmet-studio/room' }
if (!$StudioReviewDir) { $StudioReviewDir = Join-Path $repo 'test/game/helmet-studio/room' }
$OutDir = [IO.Directory]::CreateDirectory($OutDir).FullName
$work = [IO.Directory]::CreateDirectory((Join-Path $OutDir ([guid]::NewGuid().ToString()))).FullName
$game = Join-Path $work 'game'
$studio = Join-Path $work 'studio'

function Stage([string]$root, [string]$relative, [string]$source) {
    $path = Join-Path $root $relative
    [IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($path)) | Out-Null
    Copy-Item -LiteralPath $source -Destination $path
}

function Write-Archive([string]$root, [string]$name) {
    $zip = Join-Path $work $name
    [IO.Compression.ZipFile]::CreateFromDirectory($root, $zip)
    $archive = [IO.Compression.ZipFile]::OpenRead($zip)
    try {
        $files = @(Get-ChildItem -LiteralPath $root -File -Recurse)
        if ($archive.Entries.Count -ne $files.Count) { throw "Unexpected payload in $name" }
        foreach ($file in $files) {
            $relative = [IO.Path]::GetRelativePath($root, $file.FullName).Replace('\', '/')
            $entry = $archive.GetEntry($relative)
            if (!$entry) { throw "Missing $relative from $name" }
            $stream = $entry.Open()
            try { $actual = [Convert]::ToHexString([Security.Cryptography.SHA256]::HashData($stream)) }
            finally { $stream.Dispose() }
            if ($actual -ne (Get-FileHash -LiteralPath $file.FullName).Hash) { throw "Hash mismatch for $relative" }
        }
    }
    finally { $archive.Dispose() }
    $output = Join-Path $OutDir $name
    [IO.File]::Move($zip, $output, $true)
    Get-FileHash -LiteralPath $output
}

try {
    foreach ($name in 'Suit Protocol.dll','OSF Animation.dll') {
        Stage $game "SFSE/Plugins/$name" (Join-Path $BinaryDir $name)
    }
    $library = 'SFSE/Plugins/SuitProtocol/grip-library.json'
    Stage $game $library (Join-Path $repo "dist/$library")
    $fits = 'SFSE/Plugins/SuitProtocol/HelmetFits/60-vanilla-reviewed.json'
    Stage $game $fits (Join-Path $repo "dist/$fits")
    foreach ($file in Get-ChildItem -LiteralPath (Join-Path $repo 'dist/OSF') -Recurse -File) {
        Stage $game ([IO.Path]::GetRelativePath((Join-Path $repo 'dist'), $file.FullName)) $file.FullName
    }
    $removals = @(Get-ChildItem -LiteralPath $game -Recurse -Filter 'helmet_head_to_held*.af')
    if ($removals.Count -ne 1 -or $removals[0].Name -ne 'helmet_head_to_held.af') { throw 'Expected one shared removal AF' }

    foreach ($relative in 'Materials/SuitProtocolStudio/Backdrop.mat','Scripts/SPHelmetView.pex') {
        Stage $studio $relative (Join-Path $StudioRoomDir $relative)
    }
    foreach ($relative in 'SuitProtocolHelmetStudio.esm','OSF/SuitProtocol/grip-review.osf.json','OSF/SuitProtocol/helmet-review-forms.json') {
        Stage $studio $relative (Join-Path $StudioReviewDir $relative)
    }
    & (Join-Path $repo 'test/game/helmet-studio/Stage-GripEditor.ps1') -Destination $studio -StudioLibrary (Join-Path $BinaryDir 'HelmetStudioView.dll')
    Stage $studio 'Docs/Helmet Studio/Helmet Grips.md' (Join-Path $repo 'docs/HELMET_GRIPS.md')
    Stage $studio 'Docs/Helmet Studio/VANILLA_HELMET_FITS.md' (Join-Path $repo 'docs/VANILLA_HELMET_FITS.md')
    Stage $studio 'Docs/Helmet Studio/vanilla-helmet-carry-review.html' (Join-Path $repo 'docs/vanilla-helmet-carry-review.html')
    Stage $studio 'Docs/Helmet Studio/MODDED_HELMETS.md' (Join-Path $repo 'docs/MODDED_HELMETS.md')
    foreach ($manifest in Get-ChildItem -LiteralPath $game,$studio -Recurse -Filter '*.osf.json') {
        $scene = Get-Content -LiteralPath $manifest.FullName -Raw | ConvertFrom-Json
        foreach ($node in $scene.nodes) {
            foreach ($stage in $node.stages) {
                foreach ($clip in $stage.clips) {
                    if ($clip.file -and !(Test-Path -LiteralPath (Join-Path $game $clip.file) -PathType Leaf)) {
                        throw "Missing animation $($clip.file) for $($node.id)"
                    }
                }
            }
        }
    }
    Write-Archive $game 'Suit Protocol - Shared Grips.zip'
    Write-Archive $studio 'Helmet Studio - Grip Editor.zip'
    $candidates = Join-Path $work 'candidates'
    Stage $candidates 'SFSE/Plugins/SuitProtocol/HelmetFits/65-studio-vanilla-candidates.json' (Join-Path $repo 'authoring/helmet-grips/vanilla-carry-candidates.json')
    Write-Archive $candidates 'Helmet Studio - Vanilla Fit Candidates.zip'
}
finally {
    $checked = (Resolve-Path -LiteralPath $work).Path
    if ((Split-Path $checked -Parent) -ne $OutDir) { throw "Unexpected temporary path $checked" }
    Remove-Item -LiteralPath $checked -Recurse -Force
}
