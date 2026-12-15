#requires -Version 7.4
# Run through Submit-StarfieldTest.ps1 so the whole scenario owns one desktop slot.
param(
    [Parameter(Mandatory)][string]$FixtureSave,
    [switch]$DeployBuild
)
$ErrorActionPreference = 'Stop'
$repo = Split-Path $PSScriptRoot -Parent
# Leave room for the harness's archived MO2 paths in tools limited to MAX_PATH.
$bench = Join-Path $repo ('build/manual-death-reload/' + [guid]::NewGuid().ToString('N').Substring(0, 12))
$runner = Join-Path $PSScriptRoot 'Test-Companion.ps1'
$fixture = Get-Item -LiteralPath $FixtureSave
if ($fixture.Extension -ne '.sfs') { throw 'Expected a Starfield fixture save.' }
if (Get-Process Starfield,sfse_loader,ModOrganizer -ErrorAction SilentlyContinue) {
    throw '[blocked] Another game or MO2 session is active.'
}
if ($DeployBuild) {
    $mod = Join-Path $env:XSE_SF_MODS_PATH 'Suit Protocol'
    $built = Join-Path $repo 'build/windows/x64/releasedbg/Suit Protocol.dll'
    $expected = (Get-FileHash -LiteralPath $built).Hash
    Push-Location $repo
    try {
        xmake build -y -j 2 suit-protocol-deploy
        if ($LASTEXITCODE) { throw 'Suit Protocol deployment failed.' }
    } finally { Pop-Location }
    if ((Get-FileHash -LiteralPath (Join-Path $mod 'SFSE/Plugins/Suit Protocol.dll')).Hash -ne $expected) {
        throw 'Installed DLL differs from the tested build.'
    }
    Write-Host "Deployed Suit Protocol $expected"
}

Write-Host "Bench $bench"
$outcome = 'blocked'
$message = 'Private game did not start.'
try {
    $null = & $runner -Action Start -Automatic -CandidateDll '' -FixtureSave $fixture.FullName -BenchDirectory $bench
    $outcome = 'failed'
    & (Join-Path $repo 'test/game/Run-ManualDeathReload.ps1') -BenchDirectory $bench
    $outcome = 'passed'
    $message = 'Death reloaded the worn and stowed Manual saves with the expected helmet visibility.'
} catch {
    $message = $_.Exception.Message
    throw
} finally {
    if (Test-Path -LiteralPath (Join-Path $bench 'state/owner.json')) {
        & $runner -Action Stop -BenchDirectory $bench -Outcome $outcome -ResultMessage $message
        $run = Get-Content -Raw -LiteralPath (Join-Path $bench 'run.json') | ConvertFrom-Json
        $report = Get-Content -Raw -LiteralPath (Join-Path $run.path 'result.json') | ConvertFrom-Json
        if ($report.temporaryCleanup.status -ne 'removed') { throw 'Temporary profile cleanup incomplete.' }
    }
}
