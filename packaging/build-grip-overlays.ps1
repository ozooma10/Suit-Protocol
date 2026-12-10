#requires -Version 7.4
<#
.SYNOPSIS
  Zip the Shared Grips, Helmet Studio and vanilla fit candidate overlays (see docs/HELMET_GRIPS.md).
.DESCRIPTION
  BinaryDir must hold Suit Protocol.dll, OSF Animation.dll and HelmetStudioView.dll.
#>
param(
    [Parameter(Mandatory)][string] $BinaryDir,
    [string] $OutDir = "$PSScriptRoot\..\build\shared-helmet-grips"
)

$ErrorActionPreference = 'Stop'
$repo = Split-Path $PSScriptRoot -Parent
$room = Join-Path $repo 'test\game\helmet-studio\room'
$OutDir = (New-Item -ItemType Directory -Force $OutDir).FullName
$work = Join-Path ([IO.Path]::GetTempPath()) "suit-protocol-overlays-$([guid]::NewGuid())"

function Stage([string] $Overlay, [string] $Relative, [string] $Source) {
    $target = Join-Path $work $Overlay $Relative
    New-Item -ItemType Directory -Force (Split-Path $target) | Out-Null
    Copy-Item -LiteralPath $Source $target -Recurse
}

try {
    foreach ($name in 'Suit Protocol.dll', 'OSF Animation.dll') { Stage game "SFSE\Plugins\$name" (Join-Path $BinaryDir $name) }
    foreach ($file in 'SFSE\Plugins\SuitProtocol\grip-library.json', 'SFSE\Plugins\SuitProtocol\HelmetFits\60-vanilla-reviewed.json', 'OSF') {
        Stage game $file (Join-Path $repo "dist\$file")
    }

    foreach ($file in 'Materials\SuitProtocolStudio\Backdrop.mat', 'Scripts\SPHelmetView.pex', 'SuitProtocolHelmetStudio.esm',
            'OSF\SuitProtocol\grip-review.osf.json', 'OSF\SuitProtocol\helmet-review-forms.json') {
        Stage studio $file (Join-Path $room $file)
    }
    & "$repo\test\game\helmet-studio\Stage-GripEditor.ps1" -Destination "$work\studio" -StudioLibrary (Join-Path $BinaryDir 'HelmetStudioView.dll')
    Stage studio 'Docs\Helmet Studio\Helmet Grips.md' "$repo\docs\HELMET_GRIPS.md"
    foreach ($doc in 'VANILLA_HELMET_FITS.md', 'vanilla-helmet-carry-review.html', 'MODDED_HELMETS.md') {
        Stage studio "Docs\Helmet Studio\$doc" "$repo\docs\$doc"
    }

    Stage candidates 'SFSE\Plugins\SuitProtocol\HelmetFits\65-studio-vanilla-candidates.json' "$repo\authoring\helmet-grips\vanilla-carry-candidates.json"

    $archives = [ordered]@{
        game       = 'Suit Protocol - Shared Grips.zip'
        studio     = 'Helmet Studio - Grip Editor.zip'
        candidates = 'Helmet Studio - Vanilla Fit Candidates.zip'
    }
    foreach ($overlay in $archives.Keys) {
        Compress-Archive -Path "$work\$overlay\*" -DestinationPath (Join-Path $OutDir $archives[$overlay]) -Force
    }
    Write-Host "Overlays written to $OutDir"
} finally {
    if (Test-Path -LiteralPath $work) { Remove-Item -LiteralPath $work -Recurse -Force }
}
