#requires -Version 7.0
[CmdletBinding()]
param(
    # Retained for compatibility with older invocations. Routes are now direct
    # runtime documents, so Studio is no longer a build-time dependency.
    [string] $StudioDir,
    [switch] $Check
)

$ErrorActionPreference = 'Stop'
$repo = Split-Path $PSScriptRoot -Parent
$routeExportPath = Join-Path $PSScriptRoot 'helmet-route.export.json'
$overlayPath = Join-Path $PSScriptRoot 'helmet-route.overlay.osf.json'
$contractPath = Join-Path $repo 'dist\OSF\SuitProtocol\suitprotocol.routes.osf.json'
$sceneIdsPath = Join-Path $PSScriptRoot 'generated\scene-ids.json'
$profilesDefaultPath = Join-Path $PSScriptRoot 'generated\profiles-default.json'

foreach ($input in @($routeExportPath, $overlayPath, $contractPath)) {
    if (-not (Test-Path -LiteralPath $input -PathType Leaf)) {
        throw "Required route input is missing: $input"
    }
}

function Read-JsonHashtable([string] $Path) {
    return Get-Content -Raw -LiteralPath $Path |
        ConvertFrom-Json -AsHashtable -Depth 100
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

function ConvertTo-CanonicalJson([AllowNull()] [object] $Value) {
    return ConvertTo-CanonicalJsonValue $Value | ConvertTo-Json -Compress -Depth 100
}

function Write-JsonFile([string] $Path, [object] $Value) {
    $parent = Split-Path $Path -Parent
    if ($parent) { New-Item -ItemType Directory -Force -Path $parent | Out-Null }
    $text = (($Value | ConvertTo-Json -Depth 100) -replace "`r`n", "`n") + "`n"
    [IO.File]::WriteAllText($Path, $text, [Text.UTF8Encoding]::new($false))
}

$routeExport = Read-JsonHashtable $routeExportPath
$overlay = Read-JsonHashtable $overlayPath
$contract = Read-JsonHashtable $contractPath
$routes = @($overlay['routes'])
if ($routes.Count -eq 0) { throw 'The direct overlay document contains no routes.' }
$routeIds = @($routes | ForEach-Object { [string] $_['id'] })
if ($routeIds -contains '' -or @($routeIds | Sort-Object -Unique).Count -ne $routeIds.Count) {
    throw 'Every direct overlay route must have a unique non-empty id.'
}

$scenes = @($contract['scenes'])
$expectedSceneIds = @($scenes | ForEach-Object { [string] $_['id'] })
if ($expectedSceneIds -contains '' -or
    @($expectedSceneIds | Sort-Object -Unique).Count -ne $expectedSceneIds.Count) {
    throw 'Every fallback scene must have a unique non-empty id.'
}

$definition = $routeExport['definition']
$stowed = @($definition['stations'] | Where-Object { $_['id'] -eq 'stowed' })
if ($stowed.Count -ne 1) { throw 'The portable route must contain exactly one stowed station.' }
$socket = $stowed[0]['ownership']['socket']
if (-not $socket -or -not $socket['bone']) {
    throw 'The stowed station must provide a socket attachment.'
}
$suit = $definition['suit']
$expectedProfilesDefault = [ordered] @{
    default = [ordered] @{
        handoffAttachment = [ordered] @{
            node = $socket['bone']
            position = @($socket['translation'])
            rotation = @($socket['rotationDegrees'])
            scale = $socket['scale']
        }
        handoffHoldMs = $suit['holdMs']
        handoffSettleMs = $suit['settleMs']
    }
}

$stale = [Collections.Generic.List[string]]::new()
if ((ConvertTo-CanonicalJson $contract['routes']) -cne
    (ConvertTo-CanonicalJson $routes)) {
    $stale.Add($contractPath)
}
if (-not (Test-Path -LiteralPath $sceneIdsPath -PathType Leaf) -or
    (ConvertTo-CanonicalJson (Read-JsonHashtable $sceneIdsPath)) -cne
    (ConvertTo-CanonicalJson $expectedSceneIds)) {
    $stale.Add($sceneIdsPath)
}
if (-not (Test-Path -LiteralPath $profilesDefaultPath -PathType Leaf) -or
    (ConvertTo-CanonicalJson (Read-JsonHashtable $profilesDefaultPath)) -cne
    (ConvertTo-CanonicalJson $expectedProfilesDefault)) {
    $stale.Add($profilesDefaultPath)
}

if ($Check) {
    if ($stale.Count -ne 0) {
        throw "Generated route outputs are stale:`n  $($stale -join "`n  ")"
    }
    Write-Host 'OK  Suit Protocol direct route contract and sidecars are current' -ForegroundColor Green
    return
}

$contract['routes'] = $routes
Write-JsonFile $contractPath $contract
Write-JsonFile $sceneIdsPath $expectedSceneIds
Write-JsonFile $profilesDefaultPath $expectedProfilesDefault
Write-Host 'OK  Regenerated Suit Protocol direct route contract and verification sidecars' -ForegroundColor Green
