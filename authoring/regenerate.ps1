#requires -Version 7.0
[CmdletBinding()]
param(
    [string] $StudioDir,
    [switch] $Check
)

$ErrorActionPreference = 'Stop'
$repo = Split-Path $PSScriptRoot -Parent
if (-not $StudioDir) {
    $workspace = Split-Path $repo -Parent
    $StudioDir = Join-Path $workspace 'OSF Web Services\sites\studio'
}
$StudioDir = [IO.Path]::GetFullPath($StudioDir)

$package = Join-Path $StudioDir 'package.json'
$compiler = Join-Path $StudioDir 'scripts\compile-route.ts'
if (-not (Test-Path -LiteralPath $package -PathType Leaf) -or
    -not (Test-Path -LiteralPath $compiler -PathType Leaf)) {
    throw "OSF Studio route compiler not found at $StudioDir"
}

$npm = Get-Command npm -ErrorAction SilentlyContinue
if (-not $npm) { throw 'npm is required to run the OSF Studio route compiler.' }

$route = Join-Path $PSScriptRoot 'helmet-route.export.json'
$manifest = Join-Path $PSScriptRoot 'helmet-route.manifest.json'
foreach ($input in @($route, $manifest)) {
    if (-not (Test-Path -LiteralPath $input -PathType Leaf)) {
        throw "Route compiler input is missing: $input"
    }
}

$installedDefinition = Join-Path $StudioDir 'src\authoring\routes\helmet-route.json'
if (-not (Test-Path -LiteralPath $installedDefinition -PathType Leaf)) {
    throw "OSF Studio helmet route definition is missing: $installedDefinition"
}

function ConvertTo-CanonicalJsonValue {
    param([AllowNull()] [object] $Value)
    if ($null -eq $Value) { return $null }
    if ($Value -is [Collections.IDictionary]) {
        $sorted = [ordered] @{}
        foreach ($key in @($Value.Keys | Sort-Object -CaseSensitive)) {
            $sorted[[string] $key] = ConvertTo-CanonicalJsonValue $Value[$key]
        }
        return $sorted
    }
    if ($Value -is [Collections.IEnumerable] -and $Value -isnot [string]) {
        return , @($Value | ForEach-Object { ConvertTo-CanonicalJsonValue $_ })
    }
    return $Value
}

$exportDefinition = (Get-Content -Raw -LiteralPath $route | ConvertFrom-Json -AsHashtable -Depth 100)['definition']
$installed = Get-Content -Raw -LiteralPath $installedDefinition | ConvertFrom-Json -AsHashtable -Depth 100
$exportCanonical = ConvertTo-CanonicalJsonValue $exportDefinition | ConvertTo-Json -Compress -Depth 100
$installedCanonical = ConvertTo-CanonicalJsonValue $installed | ConvertTo-Json -Compress -Depth 100
if ($exportCanonical -cne $installedCanonical) {
    throw 'Suit Protocol route definition does not match the installed OSF Studio helmet route definition.'
}

$tempRoot = [IO.Path]::GetFullPath([IO.Path]::GetTempPath()).TrimEnd('\') + '\'
$generated = [IO.Path]::GetFullPath((Join-Path $tempRoot "suit-protocol-route-$([guid]::NewGuid().ToString('N'))"))
if (-not $generated.StartsWith($tempRoot, [StringComparison]::OrdinalIgnoreCase)) {
    throw "Refusing unsafe route output path: $generated"
}

try {
    New-Item -ItemType Directory -Force -Path $generated | Out-Null
    Push-Location $StudioDir
    try {
        & $npm.Source run compile:route -- `
            --route $route `
            --manifest $manifest `
            --out-dir $generated
        if ($LASTEXITCODE -ne 0) {
            throw "OSF Studio route compiler failed with exit code $LASTEXITCODE."
        }
    } finally {
        Pop-Location
    }

    $outputs = @(
        @{
            Source = Join-Path $generated 'route-contract.osf.json'
            Destination = Join-Path $repo 'dist\OSF\SuitProtocol\suitprotocol.routes.osf.json'
        },
        @{
            Source = Join-Path $generated 'scene-ids.json'
            Destination = Join-Path $PSScriptRoot 'generated\scene-ids.json'
        },
        @{
            Source = Join-Path $generated 'profiles-default.json'
            Destination = Join-Path $PSScriptRoot 'generated\profiles-default.json'
        }
    )

    if ($Check) {
        $stale = foreach ($output in $outputs) {
            if (-not (Test-Path -LiteralPath $output.Destination -PathType Leaf)) {
                $output.Destination
                continue
            }
            $expected = (Get-FileHash -LiteralPath $output.Source -Algorithm SHA256).Hash
            $actual = (Get-FileHash -LiteralPath $output.Destination -Algorithm SHA256).Hash
            if ($actual -ne $expected) { $output.Destination }
        }
        if ($stale) {
            throw "Generated route outputs are stale:`n  $($stale -join "`n  ")"
        }
        Write-Host 'OK  Suit Protocol route outputs are current' -ForegroundColor Green
    } else {
        foreach ($output in $outputs) {
            $parent = Split-Path $output.Destination -Parent
            New-Item -ItemType Directory -Force -Path $parent | Out-Null
            Copy-Item -LiteralPath $output.Source -Destination $output.Destination -Force
        }
        Write-Host 'OK  Regenerated Suit Protocol route contract and verification sidecars' -ForegroundColor Green
    }
} finally {
    if (Test-Path -LiteralPath $generated) {
        $resolved = [IO.Path]::GetFullPath($generated)
        if (-not $resolved.StartsWith($tempRoot, [StringComparison]::OrdinalIgnoreCase)) {
            throw "Refusing unsafe route cleanup path: $resolved"
        }
        Remove-Item -LiteralPath $resolved -Recurse -Force
    }
}
