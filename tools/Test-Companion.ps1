#requires -Version 7.2
[CmdletBinding()]
param(
    [ValidateSet('Start','Status','Command','Capture','Preview','Finish','Stop')][string]$Action = 'Status',
    [ValidateSet('State','Editor','Rebuild','ToggleUnowned','Picker','Next','Previous','Choice','Back','Rotate','Zoom','Close')]
    [string]$Step = 'State',
    [ValidateRange(0,11)][int]$Index = 0,
    [string]$FixtureSave = '',
    [string]$CandidateDll = $env:SUIT_TEST_DLL,
    [string]$CandidateData = '',
    [string]$BenchDirectory = '',
    [switch]$Automatic,
    [switch]$GangsAllHere,
    [switch]$AirlockCandidate,
    [switch]$MotionCapture,
    [switch]$FirstPersonCandidate,
    [string[]]$Commands = @(),
    [string]$Name = 'capture',
    [ValidateSet('passed','failed','blocked')][string]$Outcome = 'blocked',
    [string]$ResultMessage = 'Companion acceptance has not completed.',
    [string]$CandidateSettings = ''
)
$ErrorActionPreference = 'Stop'
if ($Action -eq 'Start' -and $MotionCapture -and -not $Automatic) { throw '-MotionCapture requires -Automatic.' }
if ($Action -eq 'Start' -and $FirstPersonCandidate -and $Automatic) {
    throw 'First-person testing runs in Manual mode.'
}
$repo = Split-Path $PSScriptRoot -Parent
$bench = Join-Path $repo 'build/companion-acceptance'
if ($BenchDirectory) { $bench = [IO.Path]::GetFullPath($BenchDirectory) }
$harnessPath = if ($env:SUIT_TEST_HARNESS) { $env:SUIT_TEST_HARNESS } else { Join-Path (Split-Path (Split-Path $PSScriptRoot -Parent) -Parent) 'OSF Test Harness' }
foreach ($module in @('Common','Environment','Reports')) { . (Join-Path $harnessPath ('scripts/' + $module + '.ps1')) }
$script:ArtifactRoot = Join-Path $bench 'artifacts'
$script:StateRoot = Join-Path $bench 'state'
$script:Config.SourceProfile = 'Default'
$script:MultiplayerMode = $true # Reset only this private save fixture; no Settings fixtures.
$metadata = Join-Path $bench 'run.json'
$lock = [IO.File]::Open((Join-Path $script:HarnessRoot 'state/runner.lock'), 'OpenOrCreate', 'ReadWrite', 'None')
try {
    if ($Action -eq 'Start') {
        if (@(Get-GameProcess).Count) { throw 'Close Starfield normally before starting the private companion fixture.' }
        $save = Get-Item -LiteralPath $FixtureSave
        if ($save.Extension -ine '.sfs') { throw 'FixtureSave must name an explicit .sfs file.' }
        $moExe = Join-Path $script:Config.MO2 'ModOrganizer.exe'
        if (@(Get-Process -Name ModOrganizer -ErrorAction SilentlyContinue | Where-Object Path -eq $moExe).Count) {
            throw 'An existing MO2 session blocks private startup; its ownership has not been established.'
        }
        $null = Start-RunArtifacts 'SuitCompanion'
        $suffix = $script:Run.id
        $script:Config.TestProfile = "Suit Companion $suffix"
        $script:ProfileRoot = Join-Path $script:Config.MO2 ('profiles/' + $script:Config.TestProfile)
        $script:HarnessModName = "Suit Companion $suffix - Harness"
        $script:AutoLoadModName = "Suit Companion $suffix - Auto Load"
        $outputName = "Suit Companion $suffix - Output"
        $script:FixtureRoot = Join-Path $script:Run.path 'fixture'
        $script:SaveRoot = Assert-ChildPath $script:GameDocuments (Join-Path $script:GameDocuments ('OSFTestingFixture/' + $suffix))
        $script:Run.saveDirectory = $script:SaveRoot
        $script:Run.sourceRevision = (git -C $repo rev-parse HEAD)
        $script:Run.profile = $script:Config.TestProfile
        $script:Run.harnessMod = $script:HarnessModName
        $script:Run.autoLoadMod = $script:AutoLoadModName
        $script:Run.fixtureRoot = $script:FixtureRoot
        Write-JsonFile $metadata $script:Run
        try {
            $null = New-TemporaryMO2Directory profiles $script:ProfileRoot
            foreach ($mod in @($script:HarnessModName, $script:AutoLoadModName, $outputName)) {
                $null = New-TemporaryMO2Directory mods (Join-Path $script:ModRoot $mod)
            }
            $sourceProfile = Join-Path $script:Config.MO2 'profiles/Default'
            Get-ChildItem -LiteralPath $sourceProfile -File | Copy-Item -Destination $script:ProfileRoot
            Write-JsonFile (Join-Path $script:ProfileRoot '.osf-test-harness.json') @{harnessRoot=$script:HarnessRoot; sourceProfile='Default'}
            $lines = @(Get-Content -LiteralPath (Join-Path $sourceProfile 'modlist.txt'))
            $disabled = @('OSF Test Harness','OSF Testing - Auto Load','Auto Load')
            $required = @('Suit Protocol','OSF Animation')
            if ($GangsAllHere) {
                $gangMod = "The Gang's All Here - Multiple Companions and Crew"
                $gangPlugin = 'Aurie_TheGangsAllHere.esm'
                if (!(Test-Path -LiteralPath (Join-Path $script:ModRoot "$gangMod/$gangPlugin") -PathType Leaf)) {
                    throw "Missing installed test plugin: $gangPlugin"
                }
                $required += $gangMod
                if ("-$gangMod" -notin $lines -and "+$gangMod" -notin $lines) { $lines += "+$gangMod" }
                foreach ($name in 'plugins.txt','loadorder.txt') {
                    $file = Join-Path $script:ProfileRoot $name
                    $testPlugins = @($gangPlugin)
                    $entries = @(Get-Content -LiteralPath $file | Where-Object { $_.TrimStart('*') -notin $testPlugins })
                    foreach ($plugin in $testPlugins) {
                        $entries += if ($name -eq 'plugins.txt') { "*$plugin" } else { $plugin }
                    }
                    [IO.File]::WriteAllLines($file, $entries)
                }
                $script:Run.gangsAllHere = $gangPlugin
            }
            $lines = @($lines | ForEach-Object {
                if ($FirstPersonCandidate -and $_.StartsWith('+') -and $_.Substring(1) -notin ($required + @('OSF Settings','OSF UI','Baka Achievement Enabler (SFSE)','Undelayed Launching - Latest Version')) -and $_ -notlike '+*Address Library*') { '-' + $_.Substring(1) }
                elseif ($_.StartsWith('+') -and $_.Substring(1) -in $disabled) { '-' + $_.Substring(1) }
                elseif ($_.StartsWith('-') -and $_.Substring(1) -in $required) { '+' + $_.Substring(1) }
                else { $_ }
            })
            $lines = @(@($outputName, $script:HarnessModName, $script:AutoLoadModName) | ForEach-Object { '+' + $_ }) + $lines
            [IO.File]::WriteAllLines((Join-Path $script:ProfileRoot 'modlist.txt'), $lines)
            Copy-Tree (Join-Path $script:ModRoot 'Auto Load') (Join-Path $script:ModRoot $script:AutoLoadModName)
            $payload = Join-Path $script:ModRoot $script:HarnessModName
            $pluginDir = Join-Path $payload 'SFSE/Plugins'
            [IO.Directory]::CreateDirectory($pluginDir) | Out-Null
            Copy-Item -LiteralPath (Join-Path $script:HarnessRoot 'build/bin/OSFTestHarness.dll') -Destination $pluginDir
            if ($CandidateData) {
                # Candidate content stays in the owned private mod.
                $dataRoot = (Resolve-Path -LiteralPath $CandidateData).Path
                foreach ($file in Get-ChildItem -LiteralPath $dataRoot -Recurse -File) {
                    $relative = [IO.Path]::GetRelativePath($dataRoot, $file.FullName)
                    $destination = Join-Path $payload $relative
                    [IO.Directory]::CreateDirectory((Split-Path $destination -Parent)) | Out-Null
                    Copy-Item -LiteralPath $file.FullName -Destination $destination
                }
            }
            if ($Automatic -or $FirstPersonCandidate) {
                $override = Join-Path $script:Config.MO2 'overwrite/SFSE/Plugins/OSFSettingsTestHarness.json'
                if (Test-Path -LiteralPath $override) { throw 'Shared overwrite would override private Settings isolation.' }
                $settingsRoot = if ($CandidateSettings) { (Resolve-Path -LiteralPath $CandidateSettings).Path }
                    else { Join-Path $script:HarnessRoot 'staging/OSF Settings' }
                if ($CandidateSettings -and !(Test-Path -LiteralPath (Join-Path $settingsRoot 'OSFSettingsAcceptance.esm'))) {
                    throw 'CandidateSettings requires a Settings test_harness build for private values.'
                }
                Copy-Tree $settingsRoot $payload
                if ($CandidateSettings) {
                    foreach ($relative in 'SFSE/Plugins/OSFSettings.dll','Interface/OSFSettingsMenu.swf','Interface/OSFSettingsMenu_LRG.swf') {
                        if ((Get-FileHash -LiteralPath (Join-Path $settingsRoot $relative)).Hash -ne
                            (Get-FileHash -LiteralPath (Join-Path $payload $relative)).Hash) {
                            throw "Settings candidate mismatch for $relative"
                        }
                    }
                }
                $values = Join-Path $script:Run.path 'settings-values'
                Write-JsonFile (Join-Path $pluginDir 'OSFSettingsTestHarness.json') @{valuesDir=$values; translationRegistration=$false}
                $settingsValues = if ($Automatic) { @{mode='automatic'; 'companion.enabled'=$true} }
                    else { @{mode='manual'; 'companion.enabled'=$false; 'proxy.enabled'=$true} }
                Write-JsonFile (Join-Path $values 'osf.suit-protocol.json') @{formatVersion=1; values=$settingsValues}
                $script:Run.automaticCompanion = [bool]$Automatic
                $script:Run.settingsValues = $values
            }
            if ($FirstPersonCandidate) {
                $plugins = Join-Path $script:ProfileRoot 'plugins.txt'
                $entries = @(Get-Content -LiteralPath $plugins)
                foreach ($plugin in @('SuitProtocolHelmetFixture.esm')) {
                    if ((Test-Path -LiteralPath (Join-Path $payload $plugin)) -and $entries -notcontains "*$plugin") {
                        $entries = @($entries | Where-Object { $_ -ne $plugin }) + "*$plugin"
                    }
                }
                [IO.File]::WriteAllLines($plugins, $entries)
                $custom = Join-Path $script:ProfileRoot 'StarfieldCustom.ini'
                Set-IniValue $custom Archive bInvalidateOlderFiles 1
                Set-IniValue $custom Archive sResourceDataDirsFinal ''
                Set-IniValue $custom Camera bDisableAutoVanityMode 1
                $script:Run.firstPersonCandidate = $true
            }
            $scripts = Join-Path $payload 'Scripts'
            [IO.Directory]::CreateDirectory($scripts) | Out-Null
            $dll = Join-Path $script:ModRoot 'Suit Protocol/SFSE/Plugins/Suit Protocol.dll'
            if (!$CandidateDll -and $Automatic -and $AirlockCandidate) {
                # Keep the original default for older locally built comparison fixtures.
                $CandidateDll = Join-Path $repo 'build/testhooks/windows/x64/releasedbg/Suit Protocol.dll'
            }
            if ($CandidateDll) {
                $dll = Join-Path $pluginDir 'Suit Protocol.dll'
                Copy-Item -LiteralPath $CandidateDll -Destination $dll -Force
            }
            $imports = 'C:/Modding/Starfield/PapyrusSource'
            $compiler = Join-Path $script:Config.Game 'Tools/Papyrus Compiler/PapyrusCompiler.exe'
            $fixtureScripts = @('SuitProtocolCompanionTest')
            $candidateScripts = @()
            if ($Automatic) {
                $fixtureScripts += @('SuitProtocolDoorTest','SuitProtocolFollowerTest','SuitProtocolShipTest')
                if ($MotionCapture) { $fixtureScripts += 'SuitProtocolVisualTest' }
                if ($AirlockCandidate) {
                    $candidateScripts += 'SuitProtocolNative'
                    $fixtureScripts += @('SuitProtocolAirlockTest','SuitProtocolShipDestinationTest')
                }
            }
            $candidateFiles = @(@{path=$dll;sha256=(Get-FileHash -LiteralPath $dll).Hash})
            $sourceScripts = Join-Path $repo 'dist/Scripts/Source'
            if ($CandidateData -and (Test-Path -LiteralPath (Join-Path $dataRoot 'Scripts/Source/SuitProtocolNative.psc'))) {
                $sourceScripts = Join-Path $dataRoot 'Scripts/Source'
            }
            # Older explicitly supplied comparison payloads can still contain
            # the Papyrus airlock reader. Current candidates use native reads.
            if ($Automatic -and $AirlockCandidate -and $CandidateData -and
                (Test-Path -LiteralPath (Join-Path $sourceScripts 'SuitProtocolAirlock.psc'))) {
                $candidateScripts += 'SuitProtocolAirlock'
            }
            if ($Automatic -and $CandidateData) {
                $candidateScripts += 'SuitProtocolFollowers'
                if ((Test-Path -LiteralPath (Join-Path $dataRoot 'Scripts/SuitProtocolFollowerEvents.pex')) -or
                    (Test-Path -LiteralPath (Join-Path $dataRoot 'Scripts/Source/SuitProtocolFollowerEvents.psc'))) {
                    $candidateScripts += 'SuitProtocolFollowerEvents'
                }
            }
            foreach ($name in @($fixtureScripts + $candidateScripts | Select-Object -Unique)) {
                $candidateScript = $name -in $candidateScripts
                $sourceDir = if ($candidateScript) { $sourceScripts } else { Join-Path $repo 'test/game' }
                $source = Join-Path $sourceDir ($name+'.psc')
                $pex = Join-Path $scripts ($name+'.pex')
                # Measure the supplied binary payload, including scripts compiled for an older DLL.
                $supplied = $candidateScript -and $CandidateData -and (Test-Path -LiteralPath (Join-Path $dataRoot "Scripts/$name.pex") -PathType Leaf)
                if (!$supplied) {
                    & $compiler ($name+'.psc') "-i=$sourceDir;$sourceScripts;$imports" "-o=$scripts" "-f=$imports/Starfield_Papyrus_Flags.flg"
                    if ($LASTEXITCODE) { throw "Private fixture Papyrus compile failed: $name" }
                }
                if (Test-Path -LiteralPath $source) { Copy-Item -LiteralPath $source -Destination $script:Run.path }
                if ($candidateScript) {
                    Copy-Item -LiteralPath $pex -Destination $script:Run.path
                    $candidateFiles += @{path=$pex;sha256=(Get-FileHash -LiteralPath $pex).Hash}
                }
            }
            if ($Automatic -and $AirlockCandidate) {
                Write-JsonFile (Join-Path $script:Run.path 'airlock-candidate.json') $candidateFiles
            }
            Copy-Item -LiteralPath $PSCommandPath -Destination $script:Run.path
            $seed = Join-Path $script:FixtureRoot 'saves'
            [IO.Directory]::CreateDirectory($seed) | Out-Null
            $files = @(Get-ChildItem -LiteralPath $save.DirectoryName -File | Where-Object { $_.BaseName -eq $save.BaseName -or $_.Name.StartsWith($save.Name + '.') })
            $files | Copy-Item -Destination $seed
            Write-JsonFile (Join-Path $script:FixtureRoot 'fixture.json') @{sourceSave=$save.FullName; validated=$false; files=@($files | ForEach-Object { @{name=$_.Name; sha256=(Get-FileHash -LiteralPath $_.FullName).Hash} })}
            Write-JsonFile (Join-Path $script:SaveRoot '.osf-test-harness.json') @{harnessRoot=$script:HarnessRoot}
            $settings = Join-Path $script:ProfileRoot 'settings.ini'
            Set-IniValue $settings 'General' 'LocalSaves' 'false'
            Set-IniValue $settings 'General' 'LocalSettings' 'true'
            Set-IniValue $settings 'custom_overwrites' ($script:Config.Executable.Replace(' ', '%20')) $outputName
            $relative = [IO.Path]::GetRelativePath($script:GameDocuments, $script:SaveRoot) + '\'
            foreach ($ini in @('Starfield.ini','StarfieldCustom.ini')) { Set-IniValue (Join-Path $script:ProfileRoot $ini) 'General' 'sLocalSavePath' $relative }
            if ($Automatic -or $FirstPersonCandidate) {
                foreach ($key in @('bEnableLogging','bEnableTrace')) { Set-IniValue (Join-Path $script:ProfileRoot 'StarfieldCustom.ini') 'Papyrus' $key '1' }
            }
            foreach ($key in @('bSaveOnPause','bSaveOnTravel','bSaveOnWait','bSaveOnRest')) { Set-IniValue (Join-Path $script:ProfileRoot 'StarfieldPrefs.ini') 'GamePlay' $key '0' }
            if ($MotionCapture) {
                $script:Run.motionCapture = $true
            }
            $staged = @(foreach ($name in $fixtureScripts + $candidateScripts) { Join-Path $scripts ($name + '.pex') }
                if ($CandidateData) {
                    foreach ($file in Get-ChildItem -LiteralPath $dataRoot -Recurse -File) {
                        Join-Path $payload ([IO.Path]::GetRelativePath($dataRoot, $file.FullName))
                    }
                })
            # Keep the candidate DLL first for existing report consumers.
            $payloadFiles = @($dll) + @($staged | Where-Object { $_ -ne $dll } | Sort-Object -Unique)
            Write-JsonFile (Join-Path $script:Run.path 'payload.json') @($payloadFiles | ForEach-Object {
                @{path=$_; sha256=(Get-FileHash -LiteralPath $_).Hash}
            })
            Write-JsonFile $metadata $script:Run
            Start-TestGame -RequiredTestMods (@($script:HarnessModName,$script:AutoLoadModName) + $required) -AllowProductionSettings | ConvertTo-Json -Depth 10
            Write-JsonFile $metadata $script:Run
        } catch {
            Write-JsonFile $metadata $script:Run
            Finish-RunArtifacts 'blocked' $_.Exception.Message
            throw
        }
        return
    }
    $script:Run = Read-JsonFile $metadata
    if (-not $script:Run) { throw 'Start a private companion session first.' }
    $script:Config.TestProfile = $script:Run.profile
    $script:ProfileRoot = Join-Path $script:Config.MO2 ('profiles/' + $script:Run.profile)
    $script:HarnessModName = $script:Run.harnessMod
    $script:AutoLoadModName = $script:Run.autoLoadMod
    $script:FixtureRoot = $script:Run.fixtureRoot
    $script:SaveRoot = $script:Run.saveDirectory
    switch ($Action) {
        'Status' { Get-GameState | ConvertTo-Json -Depth 10 }
        'Command' { foreach ($text in $Commands) { Invoke-ConsoleCommand $text | ConvertTo-Json -Depth 10 } }
        'Capture' { Save-Capture $Name | ConvertTo-Json -Depth 10 }
        'Preview' {
            $settings = Get-SettingsState
            if (!$script:Run['settingsValues'] -or $settings.valuesDirectory -ne $script:Run.settingsValues) {
                throw 'Preview steps require the private Settings test build and values directory.'
            }
            if ($Step -eq 'Close') {
                if ($settings.menuOpen) {
                    $null = Invoke-GameCommand 'settings-test' @{operation='performanceMenu'; open=$false}
                    $settings = Wait-Observed 'Settings closed' { Get-SettingsState } { param($s) !$s.menuOpen }
                }
            } elseif ($Step -ne 'State') {
                if (!$settings.menuOpen) {
                    if ($Step -notin 'Editor','Rebuild','ToggleUnowned') { throw 'Open the hip editor first.' }
                    $null = Invoke-GameCommand 'settings-test' @{operation='performanceMenu'; open=$true}
                }
                $settings = Wait-Observed 'Settings ready for preview command' { Get-SettingsState } {
                    param($s) $s.menuOpen -and $s.ui['initialized'] -and !$s.ui['refreshing'] -and !$s.ui['closing']
                }
                $token = [guid]::NewGuid().ToString('N')
                $previewAction = $Step.ToLowerInvariant()
                $key = 'proxy.rightCm'
                if ($Step -eq 'Rebuild') { $previewAction = 'editor'; $key = 'rebuildThumbnails' }
                if ($Step -eq 'ToggleUnowned') { $previewAction = 'togglebool'; $key = 'picker.showUnowned' }
                $request = @{operation='playerPreview'; action=$previewAction; mod='osf.suit-protocol';
                    key=$key; index=$Index; token=$token; deadline=[DateTimeOffset]::UtcNow.AddSeconds(5).ToUnixTimeMilliseconds()}
                $null = Invoke-GameCommand 'settings-test' $request 8
                $settings = Wait-Observed "Movie acknowledged $Step" { Get-SettingsState } {
                    param($s) $s.ui['previewToken'] -eq $token -or $s.ui['diagnosticError']
                } 8
                if ($settings.ui['diagnosticError']) { throw $settings.ui['diagnosticError'] }
                if ($settings.ui['previewError']) { throw $settings.ui['previewError'] }
                $ackFrame = $settings.ui['frame']
                $settings = Wait-Observed "Settled preview after $Step" { Get-SettingsState } {
                    param($s)
                    if (!$s.menuOpen -or $s.ui['previewToken'] -ne $token -or $s.ui['frame'] -lt $ackFrame + 6) {return $false}
                    $panel = $s.ui['playerView']
                    if (!$panel) {return $Step -in 'Back','ToggleUnowned'}
                    if (!$panel.ready -or !$panel.inputReady) {return $false}
                    switch ($Step) {
                        'Picker' {return $panel.expanded}
                        'Rebuild' {return $panel.expanded}
                        'Choice' {return !$panel.expanded}
                        'Back' {return !$panel.expanded}
                        default {return $true}
                    }
                } 18
            }
            $capture = if ($PSBoundParameters.ContainsKey('Name')) { Save-Capture $Name }
            [pscustomobject]@{open=$settings.menuOpen; frame=$settings.ui['frame']; mod=$settings.ui['mod'];
                panel=$settings.ui['playerView']; diagnostic=$settings.ui['diagnosticError']; error=$settings.ui['previewError'];
                screenshot=$capture} | ConvertTo-Json -Depth 8
        }
        'Finish' { Finish-RunArtifacts $Outcome $ResultMessage }
        'Stop' {
            $game = Get-OwnedGame
            if ($game) {
                # Retain the process handle so its exit code survives shutdown.
                $null = $game.Handle
                if (-not $game.CloseMainWindow()) { throw 'Owned game rejected normal window close.' }
                if (-not $game.WaitForExit(15000)) { throw 'Owned game has not exited normally; leaving the session intact.' }
                $game.Refresh()
                Add-Evidence 'shutdown' 'Owned game completed normal window close' @{pid=$game.Id; exitCode=$game.ExitCode}
                if ($game.ExitCode -ne 0) { throw "Owned game returned exit code $($game.ExitCode)." }
            }
            Finish-RunArtifacts $Outcome $ResultMessage
        }
    }
} finally { $lock.Dispose() }
