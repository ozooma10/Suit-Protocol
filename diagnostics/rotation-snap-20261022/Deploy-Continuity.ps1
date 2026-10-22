#requires -Version 7.2
# Invoke only after the other Animation qualification explicitly releases its live slot.
$ErrorActionPreference = 'Stop'
$evidence = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..\..\build\rotation-snap-20261022'))
$candidateRoot = Join-Path $evidence 'candidate-v2'
$candidate = Get-Content -LiteralPath (Join-Path $candidateRoot 'candidate.json') -Raw | ConvertFrom-Json
$receipt = Join-Path $evidence 'deployment.json'
$deployment = Get-Content -LiteralPath $receipt -Raw | ConvertFrom-Json
$backup = Join-Path $evidence 'before-continuity'
$lock = [IO.File]::Open('C:\Modding\Starfield\OSF Test Harness\state\runner.lock','OpenOrCreate','ReadWrite','None')
try {
    if (Get-Process Starfield -ErrorAction SilentlyContinue) { throw 'Starfield is running; no deployment performed.' }
    if ($candidate.installed -or (Test-Path -LiteralPath $backup)) { throw 'Continuity deployment was already attempted; inspect its receipt first.' }
    foreach ($file in $deployment.files) {
        $next = @($candidate.files | Where-Object name -eq $file.name)
        if ($next.Count -ne 1) { throw 'Candidate file list mismatch.' }
        if ((Get-FileHash -LiteralPath (Join-Path $deployment.destination $file.name)).Hash -ne $file.deployed) { throw 'Installed diagnostic pair changed; refusing to overwrite it.' }
        if ((Get-FileHash -LiteralPath (Join-Path $candidateRoot $file.name)).Hash -ne $next[0].sha256) { throw 'Candidate hash mismatch.' }
    }
    New-Item -ItemType Directory -Path $backup | Out-Null
    Copy-Item -LiteralPath $receipt -Destination (Join-Path $backup 'deployment.json')
    foreach ($file in $deployment.files) {
        Copy-Item -LiteralPath (Join-Path $deployment.destination $file.name) -Destination $backup
        if ((Get-FileHash -LiteralPath (Join-Path $backup $file.name)).Hash -ne $file.deployed) { throw 'Backup verification failed.' }
    }
    try {
        foreach ($file in $candidate.files) {
            Copy-Item -LiteralPath (Join-Path $candidateRoot $file.name) -Destination (Join-Path $deployment.destination $file.name) -Force
            if ((Get-FileHash -LiteralPath (Join-Path $deployment.destination $file.name)).Hash -ne $file.sha256) { throw 'Deployment verification failed.' }
        }
        foreach ($file in $deployment.files) { $file.deployed = ($candidate.files | Where-Object name -eq $file.name).sha256 }
        $deployment.source = $candidateRoot
        $deployment | ConvertTo-Json -Depth 5 | Set-Content -LiteralPath $receipt
        $candidate.installed = $true
        $candidate.status = 'deployed-awaiting-visual-reproduction'
        $candidate | ConvertTo-Json -Depth 5 | Set-Content -LiteralPath (Join-Path $candidateRoot 'candidate.json')
    } catch {
        foreach ($file in $deployment.files) { Copy-Item -LiteralPath (Join-Path $backup $file.name) -Destination (Join-Path $deployment.destination $file.name) -Force }
        Copy-Item -LiteralPath (Join-Path $backup 'deployment.json') -Destination $receipt -Force
        throw
    }
    'Continuity candidate installed and hash-verified. The original Restore action still restores the pre-diagnostic pair.'
} finally { $lock.Dispose() }
