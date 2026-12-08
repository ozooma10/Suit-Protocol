#requires -Version 7.2
param(
    [string]$Python = 'python',
    [string]$ReportDirectory,
    [string]$BudgetFile = (Join-Path $PSScriptRoot '../test/performance-budgets.json')
)
$ErrorActionPreference = 'Stop'
$repo = Split-Path $PSScriptRoot -Parent
Push-Location $repo
try {
    if (!$ReportDirectory) { $ReportDirectory = 'build/verification/' + (Get-Date -Format 'yyyyMMdd-HHmmss-fff') }
    $out = (New-Item -ItemType Directory -Force -Path $ReportDirectory).FullName
    $report = [ordered]@{ revision = (git rev-parse HEAD); changes = @(git status --porcelain)
        utc = [DateTimeOffset]::UtcNow; cpu = $env:PROCESSOR_IDENTIFIER; outcome = 'running'; checks = @(); binaries = @{} }

    function Check([string]$Name, [string]$Exe, [string[]]$Arguments) {
        & $Exe @Arguments 2>&1 | Tee-Object -FilePath (Join-Path $out "$Name.log") | Out-Host
        $code = $LASTEXITCODE
        $report.checks += @{name=$Name; exitCode=$code}
        if ($code -ne 0) { throw "$Name exited with code $code" }
    }

    try {
        $budget = (Resolve-Path -LiteralPath $BudgetFile).Path
        $mode = & xmake lua -c "import('core.project.config'); config.load(); print(config.get('mode'))"
        if ($LASTEXITCODE -or $mode -notin 'releasedbg','release') { throw 'Configure an optimized XMake build first (see test/README.md).' }
        $report.mode = $mode
        Copy-Item -LiteralPath $budget -Destination (Join-Path $out 'budgets.json')
        foreach ($target in 'Suit Protocol','suit-protocol-test','suit-protocol-grip-check','suit-protocol-fit-check','suit-protocol-bench') {
            Check ("build-" + $target) xmake @('build','-y',$target)
            $path = & xmake lua -c "import('core.project.config'); config.load(); import('core.project.project'); print(project.target('$target'):targetfile())"
            if ($LASTEXITCODE) { throw "Cannot resolve XMake output for $target" }
            # CommonLib's plugin rule selects a DLL during the build callback.
            if ($target -eq 'Suit Protocol') { $path = [IO.Path]::ChangeExtension($path, '.dll') }
            $file = Get-Item -LiteralPath $path
            $report.binaries[$target] = @{path=$file.FullName; sha256=(Get-FileHash -LiteralPath $file.FullName).Hash}
        }
        Check protocol $report.binaries['suit-protocol-test'].path @()
        Check grips $report.binaries['suit-protocol-grip-check'].path @('dist/SFSE/Plugins/SuitProtocol/grip-library.json')
        Check catalog $report.binaries['suit-protocol-fit-check'].path @('dist/SFSE/Plugins/SuitProtocol/HelmetFits/60-vanilla-reviewed.json')
        Check python $Python @('-m','unittest','discover','-s','test','-p','test_*.py')
        Check harness pwsh @('-NoProfile','-File','test/HarnessTests.ps1')
        Check benchmark $report.binaries['suit-protocol-bench'].path @((Join-Path $out 'bench.json'),$budget)
        $report.outcome = 'passed'
    } catch {
        $report.outcome = 'failed'
        $report.error = $_.ToString()
        throw
    } finally {
        $report | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath (Join-Path $out 'verification.json')
        Write-Host "Verification reports in $out"
    }
} finally { Pop-Location }
