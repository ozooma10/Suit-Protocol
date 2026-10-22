#requires -Version 7.2
param([ValidateSet('Deploy','Restore')][string]$Action='Deploy')
$ErrorActionPreference='Stop'
$evidence=[IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..\..\build\rotation-snap-20261022'))
$built=Join-Path $evidence 'engine\build\windows\x64\releasedbg'
$destination='C:\Modding\Starfield\MO2\mods\OSF Animation\SFSE\Plugins'
$backup=Join-Path $evidence 'before-deployment'
$receipt=Join-Path $evidence 'deployment.json'
$expectedOriginal='482715C3A518E8FCBD890980AD86B7E90FA20515CADD7483FE08D6831D00CCB6'
$expectedDiagnostic='51576F1D3C059A888357CBEB06F6F9E48F48040D712D61B73BE986825773C60D'
$lock=[IO.File]::Open('C:\Modding\Starfield\OSF Test Harness\state\runner.lock','OpenOrCreate','ReadWrite','None')
try {
    if(Get-Process Starfield -ErrorAction SilentlyContinue){throw 'Starfield is running; no files were changed.'}
    $dll=Join-Path $destination 'OSF Animation.dll'
    if($Action -eq 'Restore') {
        $state=Get-Content -LiteralPath $receipt -Raw | ConvertFrom-Json
        foreach($file in $state.files) {
            if((Get-FileHash -LiteralPath (Join-Path $destination $file.name)).Hash -ne $file.deployed){throw "Installed $($file.name) changed since this deployment; refusing to overwrite it."}
            if((Get-FileHash -LiteralPath (Join-Path $backup $file.name)).Hash -ne $file.original){throw 'Backup hash mismatch.'}
        }
        foreach($file in $state.files){Copy-Item -LiteralPath (Join-Path $backup $file.name) -Destination (Join-Path $destination $file.name) -Force}
        foreach($file in $state.files){if((Get-FileHash -LiteralPath (Join-Path $destination $file.name)).Hash -ne $file.original){throw 'Restore hash mismatch.'}}
        $state.status='restored'
        $state | ConvertTo-Json -Depth 5 | Set-Content -LiteralPath $receipt
        Write-Output 'Original Animation DLL/PDB restored and hash-verified.'
        return
    }
    if(Test-Path -LiteralPath $receipt){throw 'A deployment receipt already exists; inspect it before another deployment.'}
    if((Get-FileHash -LiteralPath $dll).Hash -ne $expectedOriginal){throw 'Installed engine changed since the source baseline was selected.'}
    if((Get-FileHash -LiteralPath (Join-Path $built 'OSF Animation.dll')).Hash -ne $expectedDiagnostic){throw 'Diagnostic build hash changed.'}
    New-Item -ItemType Directory -Path $backup -ErrorAction Stop | Out-Null
    $files=@()
    foreach($name in @('OSF Animation.dll','OSF Animation.pdb')) {
        $original=Join-Path $destination $name
        Copy-Item -LiteralPath $original -Destination (Join-Path $backup $name)
        $hash=(Get-FileHash -LiteralPath $original).Hash
        if((Get-FileHash -LiteralPath (Join-Path $backup $name)).Hash -ne $hash){throw 'Backup verification failed.'}
        $files += [ordered]@{name=$name; original=$hash; deployed=(Get-FileHash -LiteralPath (Join-Path $built $name)).Hash}
    }
    $state=[ordered]@{status='prepared'; createdUtc=[DateTime]::UtcNow.ToString('o'); source=$built; destination=$destination; backup=$backup; files=$files; gameRunning=$false; gameLaunched=$false}
    $state | ConvertTo-Json -Depth 5 | Set-Content -LiteralPath $receipt
    try {
        foreach($file in $files){Copy-Item -LiteralPath (Join-Path $built $file.name) -Destination (Join-Path $destination $file.name) -Force}
        foreach($file in $files){if((Get-FileHash -LiteralPath (Join-Path $destination $file.name)).Hash -ne $file.deployed){throw 'Deployment hash mismatch.'}}
        $state.status='deployed'
    } catch {
        foreach($file in $files){Copy-Item -LiteralPath (Join-Path $backup $file.name) -Destination (Join-Path $destination $file.name) -Force}
        $state.status='rolled-back'
        throw
    } finally {
        $state | ConvertTo-Json -Depth 5 | Set-Content -LiteralPath $receipt
    }
    Write-Output 'Diagnostic Animation 1.5 DLL/PDB deployed and hash-verified. Original pair backed up. Game not launched.'
} finally {
    $lock.Dispose()
}
