#requires -Version 7.2
[CmdletBinding()]
param(
    [ValidateSet('Start','Status','Command','Capture','Finish','Stop')][string]$Action = 'Status',
    [string]$FixtureSave = '',
    [switch]$Automatic,
    [switch]$DepartureCandidate,
    [switch]$AirlockCandidate,
    [switch]$CockpitCandidate,
    [switch]$MotionCapture,
    [string[]]$Commands = @(),
    [string]$Name = 'capture',
    [ValidateSet('passed','failed','blocked')][string]$Outcome = 'blocked',
    [string]$ResultMessage = 'Companion acceptance has not completed.'
)
$ErrorActionPreference = 'Stop'
if ($Action -eq 'Start' -and $MotionCapture -and -not $Automatic) { throw '-MotionCapture requires -Automatic.' }
$repo = Split-Path $PSScriptRoot -Parent
$bench = Join-Path $repo 'build/companion-acceptance'
. 'C:/Modding/Starfield/OSF Test Harness/scripts/Common.ps1'
. 'C:/Modding/Starfield/OSF Test Harness/scripts/Environment.ps1'
. 'C:/Modding/Starfield/OSF Test Harness/scripts/Reports.ps1'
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
            $lines = @($lines | ForEach-Object {
                if ($_.StartsWith('+') -and $_.Substring(1) -in $disabled) { '-' + $_.Substring(1) }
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
            if ($Automatic) {
                $override = Join-Path $script:Config.MO2 'overwrite/SFSE/Plugins/OSFSettingsTestHarness.json'
                if (Test-Path -LiteralPath $override) { throw 'Shared overwrite would override private Settings isolation.' }
                Copy-Tree (Join-Path $script:HarnessRoot 'staging/OSF Settings') $payload
                $values = Join-Path $script:Run.path 'settings-values'
                Write-JsonFile (Join-Path $pluginDir 'OSFSettingsTestHarness.json') @{valuesDir=$values; translationRegistration=$false}
                Write-JsonFile (Join-Path $values 'osf.suit-protocol.json') @{formatVersion=1; values=@{mode='follow_game'; 'companion.enabled'=$true}}
                $script:Run.automaticCompanion = $true
                $script:Run.settingsValues = $values
            }
            $scripts = Join-Path $payload 'Scripts'
            [IO.Directory]::CreateDirectory($scripts) | Out-Null
            $dll = Join-Path $script:ModRoot 'Suit Protocol/SFSE/Plugins/Suit Protocol.dll'
            $imports = 'C:/Modding/Starfield/PapyrusSource'
            $compiler = Join-Path $script:Config.Game 'Tools/Papyrus Compiler/PapyrusCompiler.exe'
            & $compiler 'SuitProtocolCompanionTest.psc' "-i=$(Join-Path $repo 'test/game');$(Join-Path $repo 'dist/Scripts/Source');$imports" "-o=$scripts" "-f=$imports/Starfield_Papyrus_Flags.flg"
            if ($LASTEXITCODE) { throw 'Private companion fixture Papyrus compile failed.' }
            if ($Automatic) {
                if ($MotionCapture) {
                    & $compiler 'SuitProtocolVisualTest.psc' "-i=$(Join-Path $repo 'test/game');$(Join-Path $repo 'dist/Scripts/Source');$imports" "-o=$scripts" "-f=$imports/Starfield_Papyrus_Flags.flg"
                    if ($LASTEXITCODE) { throw 'Private visual fixture compile failed.' }
                    Copy-Item -LiteralPath (Join-Path $repo 'test/game/SuitProtocolVisualTest.psc') -Destination $script:Run.path
                }
                if ($AirlockCandidate -or $CockpitCandidate) {
                    $candidate = Join-Path $repo 'build/local-20261020/windows/x64/releasedbg/Suit Protocol.dll'
                    Copy-Item -LiteralPath $candidate -Destination $pluginDir
                    $dll = Join-Path $pluginDir 'Suit Protocol.dll'
                    $candidateFiles = @(@{path=$dll;sha256=(Get-FileHash $dll).Hash})
                    foreach ($name in @('SuitProtocolAirlock','SuitProtocolNative','SuitProtocolDeparture')) {
                        & $compiler ($name+'.psc') "-i=$(Join-Path $repo 'dist/Scripts/Source');$imports" "-o=$scripts" "-f=$imports/Starfield_Papyrus_Flags.flg"
                        if ($LASTEXITCODE) { throw ('Private airlock candidate compile failed: '+$name) }
                        Copy-Item -LiteralPath (Join-Path $repo ('dist/Scripts/Source/'+$name+'.psc')) -Destination $script:Run.path
                        Copy-Item -LiteralPath (Join-Path $scripts ($name+'.pex')) -Destination $script:Run.path
                        $candidateFiles += @{path=(Join-Path $scripts ($name+'.pex'));sha256=(Get-FileHash (Join-Path $scripts ($name+'.pex'))).Hash}
                    }
                    & $compiler 'SuitProtocolAirlockTest.psc' "-i=$(Join-Path $repo 'test/game');$(Join-Path $repo 'dist/Scripts/Source');$imports" "-o=$scripts" "-f=$imports/Starfield_Papyrus_Flags.flg"
                    if ($LASTEXITCODE) { throw 'Private airlock fixture compile failed.' }
                    Copy-Item -LiteralPath (Join-Path $repo 'test/game/SuitProtocolAirlockTest.psc') -Destination $script:Run.path
                    Write-JsonFile (Join-Path $script:Run.path 'airlock-candidate.json') $candidateFiles
                }
                if ($DepartureCandidate) {
                    & $compiler 'SuitProtocolDeparture.psc' "-i=$(Join-Path $repo 'dist/Scripts/Source');$imports" "-o=$scripts" "-f=$imports/Starfield_Papyrus_Flags.flg"
                    if ($LASTEXITCODE) { throw 'Private departure candidate Papyrus compile failed.' }
                    Copy-Item -LiteralPath (Join-Path $repo 'dist/Scripts/Source/SuitProtocolDeparture.psc') -Destination $script:Run.path
                    Copy-Item -LiteralPath (Join-Path $scripts 'SuitProtocolDeparture.pex') -Destination $script:Run.path
                    Write-JsonFile (Join-Path $script:Run.path 'departure-candidate.json') @{path=(Join-Path $scripts 'SuitProtocolDeparture.pex');sha256=(Get-FileHash (Join-Path $scripts 'SuitProtocolDeparture.pex')).Hash}
                }
                & $compiler 'SuitProtocolDepartureTest.psc' "-i=$(Join-Path $repo 'test/game');$(Join-Path $repo 'dist/Scripts/Source');$imports" "-o=$scripts" "-f=$imports/Starfield_Papyrus_Flags.flg"
                if ($LASTEXITCODE) { throw 'Private departure fixture Papyrus compile failed.' }
                & $compiler 'SuitProtocolApproachProbe.psc' "-i=$(Join-Path $repo 'test/game');$(Join-Path $repo 'dist/Scripts/Source');$imports" "-o=$scripts" "-f=$imports/Starfield_Papyrus_Flags.flg"
                if ($LASTEXITCODE) { throw 'Private approach probe Papyrus compile failed.' }
                Copy-Item -LiteralPath (Join-Path $repo 'test/game/SuitProtocolApproachProbe.psc') -Destination $script:Run.path
                Copy-Item -LiteralPath (Join-Path $repo 'test/game/SuitProtocolDepartureTest.psc') -Destination $script:Run.path
                & $compiler 'SuitProtocolFollowerTest.psc' "-i=$(Join-Path $repo 'test/game');$(Join-Path $repo 'dist/Scripts/Source');$imports" "-o=$scripts" "-f=$imports/Starfield_Papyrus_Flags.flg"
                if ($LASTEXITCODE) { throw 'Private follower fixture Papyrus compile failed.' }
                Copy-Item -LiteralPath (Join-Path $repo 'test/game/SuitProtocolFollowerTest.psc') -Destination $script:Run.path
                & $compiler 'SuitProtocolShipTest.psc' "-i=$(Join-Path $repo 'test/game');$(Join-Path $repo 'dist/Scripts/Source');$imports" "-o=$scripts" "-f=$imports/Starfield_Papyrus_Flags.flg"
                if ($LASTEXITCODE) { throw 'Private ship fixture compile failed.' }
                Copy-Item -LiteralPath (Join-Path $repo 'test/game/SuitProtocolShipTest.psc') -Destination $script:Run.path
                if ($CockpitCandidate) {
                    & $compiler 'SuitProtocolCockpitTest.psc' "-i=$(Join-Path $repo 'test/game');$(Join-Path $repo 'dist/Scripts/Source');$imports" "-o=$scripts" "-f=$imports/Starfield_Papyrus_Flags.flg"
                    if ($LASTEXITCODE) { throw 'Private cockpit fixture compile failed.' }
                    Copy-Item -LiteralPath (Join-Path $repo 'test/game/SuitProtocolCockpitTest.psc') -Destination $script:Run.path
                    & $compiler 'SuitProtocolShipDestinationTest.psc' "-i=$(Join-Path $repo 'test/game');$(Join-Path $repo 'dist/Scripts/Source');$imports" "-o=$scripts" "-f=$imports/Starfield_Papyrus_Flags.flg"
                    if ($LASTEXITCODE) { throw 'Private ship destination fixture compile failed.' }
                    Copy-Item -LiteralPath (Join-Path $repo 'test/game/SuitProtocolShipDestinationTest.psc') -Destination $script:Run.path
                    $script:Run.cockpitCandidate = $true
                }
            }
            Copy-Item -LiteralPath $PSCommandPath -Destination $script:Run.path
            Copy-Item -LiteralPath (Join-Path $repo 'test/game/SuitProtocolCompanionTest.psc') -Destination $script:Run.path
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
            if ($Automatic) {
                foreach ($key in @('bEnableLogging','bEnableTrace')) { Set-IniValue (Join-Path $script:ProfileRoot 'StarfieldCustom.ini') 'Papyrus' $key '1' }
            }
            foreach ($key in @('bSaveOnPause','bSaveOnTravel','bSaveOnWait','bSaveOnRest')) { Set-IniValue (Join-Path $script:ProfileRoot 'StarfieldPrefs.ini') 'GamePlay' $key '0' }
            if ($MotionCapture) {
                $script:Run.motionCapture = $true
            }
            Write-JsonFile (Join-Path $script:Run.path 'payload.json') @(@{path=$dll; sha256=(Get-FileHash -LiteralPath $dll).Hash}, @{path=(Join-Path $scripts 'SuitProtocolCompanionTest.pex'); sha256=(Get-FileHash -LiteralPath (Join-Path $scripts 'SuitProtocolCompanionTest.pex')).Hash})
            Write-JsonFile $metadata $script:Run
            Start-TestGame -RequiredTestMods @($script:HarnessModName,$script:AutoLoadModName,'Suit Protocol','OSF Animation') -AllowProductionSettings | ConvertTo-Json -Depth 10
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
