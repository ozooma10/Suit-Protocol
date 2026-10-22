#requires -Version 7.2
[CmdletBinding()]
param(
    [ValidateSet('Start','Status','Command','Capture','Stop')][string]$Action = 'Status',
    [Parameter(Mandatory)][string]$BenchDirectory,
    [string]$FixtureRoot,
    [string]$FixtureMod,
    [string[]]$HelmetPlugins = @('SuitProtocolHelmetFixture.esm'),
    [string]$HelmetRecord = 'suitprotocolhelmetfixture.esm|000801',
    [string]$ModProvenance,
    [string]$MeshConverter,
    [switch]$BaselineOnly,
    [switch]$ExpectExcluded,
    [string[]]$Commands = @(),
    [string]$Name = 'capture',
    [ValidateSet('passed','failed','blocked')][string]$Outcome = 'blocked',
    [string]$ResultMessage = 'Installed helmet visual acceptance is pending.'
)
$ErrorActionPreference = 'Stop'
$repo = Split-Path $PSScriptRoot -Parent
$harness = if ($env:SUIT_TEST_HARNESS) { $env:SUIT_TEST_HARNESS } else { Join-Path (Split-Path $repo) 'OSF Test Harness' }
foreach ($module in @('Common','Environment','Reports')) { . (Join-Path $harness "scripts/$module.ps1") }
$bench = [IO.Path]::GetFullPath($BenchDirectory)
$script:ArtifactRoot = Join-Path $bench 'artifacts'
$script:StateRoot = Join-Path $bench 'state'
$script:MultiplayerMode = $true
$metadata = Join-Path $bench 'run.json'
$lock = [IO.File]::Open((Join-Path $harness 'state/runner.lock'), 'OpenOrCreate', 'ReadWrite', 'None')
try {
    if ($Action -eq 'Start') {
        if (@(Get-GameProcess).Count) { throw 'An existing game blocks a fresh helmet test.' }
        if (Get-Process ModOrganizer -ErrorAction SilentlyContinue) { throw 'Close idle MO2 normally before creating the private profile.' }
        foreach ($required in @($FixtureRoot,$FixtureMod,$MeshConverter)) {
            if (-not $required -or -not (Test-Path -LiteralPath $required)) { throw 'Start requires existing FixtureRoot, FixtureMod and MeshConverter paths.' }
        }
        if (-not $BaselineOnly) {
            if ($HelmetRecord -notmatch '^[^\\/|]+\.(esm|esp|esl)\|[0-9a-fA-F]{6}$') { throw 'HelmetRecord must be plugin.ext|local hex FormID (six digits).' }
            foreach ($plugin in $HelmetPlugins) {
                if ($plugin -notmatch '^[^\\/]+\.(esm|esp|esl)$' -or -not (Test-Path -LiteralPath (Join-Path $FixtureMod $plugin) -PathType Leaf)) {
                    throw "Missing Data-root helmet plugin: $plugin"
                }
            }
            if ($ModProvenance -and -not (Test-Path -LiteralPath $ModProvenance -PathType Leaf)) { throw 'Missing mod provenance file.' }
        }
        $null = Start-RunArtifacts 'SuitHelmetFits'
        $script:Config.TestProfile = "Suit Helmet Fits $($script:Run.id)"
        $script:ProfileRoot = Join-Path $script:Config.MO2 ('profiles/' + $script:Config.TestProfile)
        $script:HarnessModName = $script:Config.TestProfile + ' - Hosts'
        $script:AutoLoadModName = $script:HarnessModName
        $modName = $script:Config.TestProfile + ' - Helmet'
        $outputName = $script:Config.TestProfile + ' - Output'
        $script:FixtureRoot = (Resolve-Path -LiteralPath $FixtureRoot).Path
        $script:SaveRoot = Assert-ChildPath $script:GameDocuments (Join-Path $script:GameDocuments ('OSFTestingFixture/' + $script:Run.id))
        $script:Run.profile = $script:Config.TestProfile
        $script:Run.harnessMod = $script:HarnessModName
        $script:Run.fixtureRoot = $script:FixtureRoot
        $script:Run.saveDirectory = $script:SaveRoot
        $script:Run.helmetRecord = $HelmetRecord.ToLowerInvariant()
        $script:Run.helmetPlugins = $HelmetPlugins
        $script:Run.expectExcluded = [bool]$ExpectExcluded
        $script:Run.sourceRevision = (git -C $repo rev-parse HEAD)
        Write-JsonFile $metadata $script:Run
        try {
            New-TemporaryMO2Directory profiles $script:ProfileRoot
            $sourceProfile = Join-Path $script:Config.MO2 'profiles/Suit Protocol Arrival Testing'
            Get-ChildItem -LiteralPath $sourceProfile -File | Copy-Item -Destination $script:ProfileRoot
            Write-JsonFile (Join-Path $script:ProfileRoot '.osf-test-harness.json') @{harnessRoot=$harness;sourceProfile='Default'}
            foreach ($mod in @($script:HarnessModName,$modName,$outputName)) {
                New-TemporaryMO2Directory mods (Join-Path $script:ModRoot $mod)
            }
            $hosts = Join-Path $script:ModRoot $script:HarnessModName
            foreach ($source in @('Suit Protocol Arrival - Settings','Suit Protocol Arrival - Auto Load','Trainwreck - A Crash Logger')) {
                Copy-Tree (Join-Path $script:ModRoot $source) $hosts
            }
            Copy-Item -LiteralPath (Join-Path $harness 'build/bin/OSFTestHarness.dll') -Destination (Join-Path $hosts 'SFSE/Plugins') -Force
            # Keep crash logs, without a dialog/report uploader retaining the
            # dead game's log handles and breaking the following startup.
            $crashConfig = Join-Path $hosts 'SFSE/Plugins/trainwreck/post_mortem.toml'
            [IO.Directory]::CreateDirectory((Split-Path $crashConfig)) | Out-Null
            [IO.File]::WriteAllText($crashConfig, "[General]`nAutoOpenLog = false`nPromptUpload = false`n")
            Write-JsonFile (Join-Path $hosts 'SFSE/Plugins/OSFSettingsTestHarness.json') @{valuesDir=(Join-Path $script:StateRoot 'settings-values');translationRegistration=$false}
            Write-JsonFile (Join-Path $script:StateRoot 'settings-values/osf.suit-protocol.json') @{formatVersion=1;values=@{mode='automatic'}}
            if (-not $BaselineOnly) { Copy-Tree $FixtureMod (Join-Path $script:ModRoot $modName) }
            $enabled = @($outputName,$modName,$script:HarnessModName,'Suit Protocol','OSF Animation','Baka Achievement Enabler (SFSE)')
            $enabled += @(Get-Content (Join-Path $sourceProfile 'modlist.txt') | Where-Object { $_ -like '+*SFSE Address Library*' } | ForEach-Object { $_.Substring(1) })
            $oldMods = @(Get-Content (Join-Path $sourceProfile 'modlist.txt') | ForEach-Object { if ($_.StartsWith('+')) { '-' + $_.Substring(1) } else { $_ } })
            [IO.File]::WriteAllLines((Join-Path $script:ProfileRoot 'modlist.txt'), @($enabled | ForEach-Object { '+' + $_ }) + @($oldMods | Where-Object { $_.TrimStart('+','-') -notin $enabled }))
            if (-not $BaselineOnly) {
                foreach ($plugin in $HelmetPlugins) {
                    Add-Content -LiteralPath (Join-Path $script:ProfileRoot 'plugins.txt') -Value ('*' + $plugin)
                    Add-Content -LiteralPath (Join-Path $script:ProfileRoot 'loadorder.txt') -Value $plugin
                }
            }
            Set-IniValue (Join-Path $script:ProfileRoot 'settings.ini') 'General' 'LocalSaves' 'false'
            Set-IniValue (Join-Path $script:ProfileRoot 'settings.ini') 'General' 'LocalSettings' 'true'
            Set-IniValue (Join-Path $script:ProfileRoot 'settings.ini') 'custom_overwrites' ($script:Config.Executable.Replace(' ','%20')) $outputName
            Write-JsonFile (Join-Path $script:SaveRoot '.osf-test-harness.json') @{harnessRoot=$harness}
            $relative = [IO.Path]::GetRelativePath($script:GameDocuments,$script:SaveRoot) + '\'
            foreach ($ini in @('Starfield.ini','StarfieldCustom.ini')) {
                Set-IniValue (Join-Path $script:ProfileRoot $ini) 'General' 'sLocalSavePath' $relative
                Set-IniValue (Join-Path $script:ProfileRoot $ini) 'General' 'bAlwaysActive' '1'
            }
            $generated = Join-Path $script:ModRoot $modName
            & python (Join-Path $repo 'authoring/fit_installed_helmets.py') --data (Join-Path $script:Config.Game 'Data') --mo2-profile $script:ProfileRoot --mesh-converter $MeshConverter --output $generated --cache (Join-Path $bench 'cache') --report (Join-Path $script:Run.path 'fit-report.json') *> (Join-Path $script:Run.path 'fit-generation.log')
            if ($LASTEXITCODE) { throw 'Installed helmet generation failed; inspect fit-generation.log.' }
            $fits = Read-JsonFile (Join-Path $generated 'SFSE/Plugins/SuitProtocol/HelmetFits/50-installed.json')
            if (-not $BaselineOnly) {
                $report = Read-JsonFile (Join-Path $script:Run.path 'fit-report.json')
                $helmet = @($report.helmets | Where-Object form -EQ $HelmetRecord)
                $pair = @($fits.fits | Where-Object {
                    $helmet.Count -eq 1 -and $_.ground -eq $helmet[0].ground -and $_.worn -eq $helmet[0].wornMale
                })
                if ($pair.Count -ne 1 -or ($pair[0].ContainsKey('disabled') -and [bool]$pair[0].disabled) -ne [bool]$ExpectExcluded) {
                    throw "The selected helmet $HelmetRecord did not match expected exclusion=$ExpectExcluded; inspect fit-report.json before launching."
                }
            }
            Copy-Item (Join-Path $generated 'SFSE/Plugins/SuitProtocol/HelmetFits/50-installed.json') (Join-Path $script:Run.path '50-installed.json')
            $payload = @((Join-Path $script:ModRoot 'Suit Protocol/SFSE/Plugins/Suit Protocol.dll'),(Join-Path $generated 'SFSE/Plugins/SuitProtocol/HelmetFits/50-installed.json'))
            if (-not $BaselineOnly) {
                if (Test-Path -LiteralPath (Join-Path $generated 'fixture.json')) {
                    Copy-Item (Join-Path $generated 'fixture.json') (Join-Path $script:Run.path 'helmet-fixture.json')
                }
                if ($ModProvenance) { Copy-Item -LiteralPath $ModProvenance -Destination (Join-Path $script:Run.path 'mod-provenance.json') }
                $payload += @($HelmetPlugins | ForEach-Object { Join-Path $generated $_ })
            }
            Write-JsonFile (Join-Path $script:Run.path 'payload.json') @($payload | ForEach-Object { Get-FileHash -LiteralPath $_ | Select-Object Path,Hash })
            Copy-Item -LiteralPath $PSCommandPath -Destination $script:Run.path
            Write-JsonFile $metadata $script:Run
            $state = Start-TestGame -RequiredTestMods @($script:HarnessModName,$modName,'Suit Protocol','OSF Animation')
            Write-JsonFile $metadata $script:Run
            $state | ConvertTo-Json -Depth 12
        } catch {
            $failure = $_
            Stop-TestGame
            Finish-RunArtifacts failed $failure.ToString()
            Write-JsonFile $metadata $script:Run
            throw $failure
        }
        return
    }
    $script:Run = Read-JsonFile $metadata
    if (-not $script:Run) { throw 'Start the private helmet fixture first.' }
    $script:Config.TestProfile = $script:Run.profile
    $script:ProfileRoot = Join-Path $script:Config.MO2 ('profiles/' + $script:Run.profile)
    $script:HarnessModName = $script:Run.harnessMod
    $script:AutoLoadModName = $script:HarnessModName
    $script:FixtureRoot = $script:Run.fixtureRoot
    $script:SaveRoot = $script:Run.saveDirectory
    switch ($Action) {
        Status { Get-GameState | ConvertTo-Json -Depth 12 }
        Command {
            foreach ($command in $Commands) { Invoke-ConsoleCommand $command | ConvertTo-Json -Depth 6 }
            Get-GameState | ConvertTo-Json -Depth 12
        }
        Capture { Save-Capture $Name }
        Stop {
            Stop-TestGame
            Finish-RunArtifacts $Outcome $ResultMessage
            Write-JsonFile $metadata $script:Run
        }
    }
} finally { $lock.Dispose() }
