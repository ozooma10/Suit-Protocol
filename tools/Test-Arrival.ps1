#requires -Version 7.2
[CmdletBinding()]
param(
    [ValidateSet('Prepare','Start','Status','Wait','Command','Capture','Stop')]
    [string]$Action = 'Status',
    [string[]]$Commands = @(),
    [string]$Name = 'capture',
    [ValidateSet('passed','failed','blocked')][string]$Outcome = 'blocked',
    [string]$ResultMessage = 'Individual acceptance outcomes have not been recorded yet.',
    [switch]$DeployBuild,
    [ValidateRange(0,30)][double]$WaitSeconds = 0
)
$ErrorActionPreference = 'Stop'
# Background only. Reuse the harness's ownership, mailbox, capture and fixture contracts.
. 'C:\Modding\Starfield\OSF Test Harness\scripts\Common.ps1'
. 'C:\Modding\Starfield\OSF Test Harness\scripts\Environment.ps1'
. 'C:\Modding\Starfield\OSF Test Harness\scripts\Reports.ps1'
$benchRoot = Join-Path (Split-Path $PSScriptRoot -Parent) 'build\arrival-acceptance'
$script:StateRoot = Join-Path $benchRoot 'state'
$script:ArtifactRoot = Join-Path $benchRoot 'artifacts'
$script:FixtureRoot = Join-Path $benchRoot 'fixture'
$script:Config.TestProfile = 'Suit Protocol Arrival Testing'
$script:ProfileRoot = Join-Path $script:Config.MO2 ('profiles\' + $script:Config.TestProfile)
$script:HarnessModName = 'Suit Protocol Arrival - Harness'
$script:AutoLoadModName = 'Suit Protocol Arrival - Auto Load'
$outputMod = 'Suit Protocol Arrival - Output'
$settingsMod = 'Suit Protocol Arrival - Settings'
$script:SaveRoot = Join-Path $script:GameDocuments 'OSFTestingFixture\SuitProtocolArrival'
$script:MultiplayerMode = $true # Reset only this run's saves, leaving private Settings intact.
$metadata = Join-Path $benchRoot 'run.json'
[IO.Directory]::CreateDirectory($script:StateRoot) | Out-Null
$lock = [IO.File]::Open((Join-Path $script:HarnessRoot 'state\runner.lock'), [IO.FileMode]::OpenOrCreate, [IO.FileAccess]::ReadWrite, [IO.FileShare]::None)
try {
    if ($Action -eq 'Prepare') {
        if (@(Get-GameProcess).Count) { throw 'An existing game blocks profile preparation.' }
        if (Test-Path -LiteralPath $script:ProfileRoot) { throw 'Arrival profile already exists; inspect it before reuse.' }
        $runtimeVersion = (Get-Item -LiteralPath (Join-Path $script:Config.Game 'Starfield.exe')).VersionInfo.FileVersion.Trim()
        $libraryFile = 'SFSE\Plugins\versionlib-' + $runtimeVersion.Replace('.','-') + '.bin'
        $libraries = @(Get-ChildItem -LiteralPath $script:ModRoot -Directory | Where-Object {
            Test-Path -LiteralPath (Join-Path $_.FullName $libraryFile) -PathType Leaf
        })
        if ($libraries.Count -ne 1) { throw "Expected one installed Address Library for $runtimeVersion; found $($libraries.Count)." }
        $null = Start-RunArtifacts 'SuitProtocolArrival'
        [IO.Directory]::CreateDirectory($script:ProfileRoot) | Out-Null
        Get-ChildItem (Join-Path $script:Config.MO2 'profiles\Default') -File | Copy-Item -Destination $script:ProfileRoot
        Write-JsonFile (Join-Path $script:ProfileRoot '.osf-test-harness.json') @{harnessRoot=$script:HarnessRoot; sourceProfile='Default'}
        $enabled = @($outputMod,$settingsMod,$script:HarnessModName,$script:AutoLoadModName,'Suit Protocol','OSF Animation',$libraries[0].Name,'Baka Achievement Enabler (SFSE)','Trainwreck - A Crash Logger')
        $lines = @(Get-Content (Join-Path $script:ProfileRoot 'modlist.txt') | ForEach-Object { if ($_.StartsWith('+')) { '-' + $_.Substring(1) } else { $_ } })
        $lines = @($enabled | ForEach-Object { '+' + $_ }) + @($lines | Where-Object { $_.TrimStart('+','-') -notin $enabled })
        [IO.File]::WriteAllLines((Join-Path $script:ProfileRoot 'modlist.txt'), $lines)
        foreach ($mod in @($outputMod,$settingsMod,$script:HarnessModName,$script:AutoLoadModName)) {
            $destination = Assert-ChildPath $script:ModRoot (Join-Path $script:ModRoot $mod)
            if (Test-Path -LiteralPath $destination) { throw "Private mod already exists: $destination" }
            [IO.Directory]::CreateDirectory($destination) | Out-Null
        }
        Copy-Tree (Join-Path $script:HarnessRoot 'staging\OSF Settings') (Join-Path $script:ModRoot $settingsMod)
        Copy-Tree (Join-Path $script:ModRoot 'Auto Load') (Join-Path $script:ModRoot $script:AutoLoadModName)
        $pluginDir = Join-Path $script:ModRoot ($script:HarnessModName + '\SFSE\Plugins')
        [IO.Directory]::CreateDirectory($pluginDir) | Out-Null
        Copy-Item (Join-Path $script:HarnessRoot 'build\bin\OSFTestHarness.dll') $pluginDir
        Copy-Tree (Join-Path $script:HarnessRoot 'fixtures\saves') (Join-Path $script:FixtureRoot 'saves')
        Copy-Item (Join-Path $script:HarnessRoot 'fixtures\fixture.json') $script:FixtureRoot
        if (Test-Path -LiteralPath $script:SaveRoot) { throw 'Arrival save directory already exists.' }
        Write-JsonFile (Join-Path $script:SaveRoot '.osf-test-harness.json') @{harnessRoot=$script:HarnessRoot}
        Write-JsonFile (Join-Path $script:ModRoot ($settingsMod + '\SFSE\Plugins\OSFSettingsTestHarness.json')) @{valuesDir=(Join-Path $script:StateRoot 'settings-values'); translationRegistration=$false}
        Write-JsonFile (Join-Path $script:StateRoot 'settings-values\osf.suit-protocol.json') @{formatVersion=1; values=@{mode='follow_game'}}
        Set-IniValue (Join-Path $script:ProfileRoot 'settings.ini') 'General' 'LocalSaves' 'false'
        Set-IniValue (Join-Path $script:ProfileRoot 'settings.ini') 'General' 'LocalSettings' 'true'
        Set-IniValue (Join-Path $script:ProfileRoot 'settings.ini') 'custom_overwrites' ($script:Config.Executable.Replace(' ','%20')) $outputMod
        foreach ($ini in @('Starfield.ini','StarfieldCustom.ini')) {
            Set-IniValue (Join-Path $script:ProfileRoot $ini) 'General' 'sLocalSavePath' 'OSFTestingFixture\SuitProtocolArrival\'
            Set-IniValue (Join-Path $script:ProfileRoot $ini) 'General' 'bAlwaysActive' '1'
        }
        Set-IniValue (Join-Path $script:ProfileRoot 'StarfieldCustom.ini') 'Archive' 'bInvalidateOlderFiles' '1'
        Set-IniValue (Join-Path $script:ProfileRoot 'StarfieldCustom.ini') 'Archive' 'sResourceDataDirsFinal' ''
        foreach ($key in @('bSaveOnPause','bSaveOnTravel','bSaveOnWait','bSaveOnRest')) { Set-IniValue (Join-Path $script:ProfileRoot 'StarfieldPrefs.ini') 'GamePlay' $key '0' }
        $payload = @('Suit Protocol\SFSE\Plugins\Suit Protocol.dll','Suit Protocol\OSF\SuitProtocol\suitprotocol.osf.json','Suit Protocol\OSF\SuitProtocol\helmet-model-fits.osf.json','Suit Protocol\SFSE\Plugins\SuitProtocol\profiles.json','OSF Animation\SFSE\Plugins\OSF Animation.dll',($settingsMod+'\SFSE\Plugins\OSFSettings.dll'),($script:HarnessModName+'\SFSE\Plugins\OSFTestHarness.dll'))
        Write-JsonFile (Join-Path $script:Run.path 'payload.json') @($payload | ForEach-Object { Get-FileHash (Join-Path $script:ModRoot $_) | Select-Object Path,Hash })
        Write-JsonFile $metadata $script:Run
        Write-Output $script:Run.path
        return
    }
    $script:Run = Read-JsonFile $metadata
    if (-not $script:Run) { throw 'Prepare the isolated arrival session first.' }
    switch ($Action) {
        'Start' {
            if (@(Get-GameProcess).Count) { throw 'An existing game blocks a fresh arrival run.' }
            $null = Start-RunArtifacts 'SuitProtocolArrival'
            # A previously used save directory can be repopulated by Steam.
            # Give every launch a new owned child, as the canonical runner does.
            $script:SaveRoot = Assert-ChildPath (Join-Path $script:GameDocuments 'OSFTestingFixture') (Join-Path $script:GameDocuments ('OSFTestingFixture\' + $script:Run.id))
            $script:Run.saveDirectory = $script:SaveRoot
            Write-JsonFile (Join-Path $script:SaveRoot '.osf-test-harness.json') @{harnessRoot=$script:HarnessRoot}
            $saveRelative = [IO.Path]::GetRelativePath($script:GameDocuments, $script:SaveRoot) + '\'
            foreach ($ini in @('Starfield.ini','StarfieldCustom.ini')) {
                Set-IniValue (Join-Path $script:ProfileRoot $ini) 'General' 'sLocalSavePath' $saveRelative
            }
            Copy-Item -LiteralPath $PSCommandPath -Destination (Join-Path $script:Run.path 'Test-Arrival.ps1')
            if ($DeployBuild) {
                $build = Join-Path (Split-Path $PSScriptRoot -Parent) 'build\revival\windows\x64\releasedbg'
                $installed = Join-Path $script:ModRoot 'Suit Protocol\SFSE\Plugins'
                $backup = Join-Path $script:Run.path 'previous-binaries'
                [IO.Directory]::CreateDirectory($backup) | Out-Null
                $receipt = foreach ($file in @('Suit Protocol.dll','Suit Protocol.pdb')) {
                    $source = Join-Path $build $file
                    $target = Join-Path $installed $file
                    if (-not (Test-Path -LiteralPath $source)) { throw "Build missing: $source" }
                    $before = if (Test-Path -LiteralPath $target) {
                        Copy-Item -LiteralPath $target -Destination $backup
                        (Get-FileHash -LiteralPath $target).Hash
                    }
                    Copy-Item -LiteralPath $source -Destination $target -Force
                    $hash = (Get-FileHash -LiteralPath $target).Hash
                    if ($hash -ne (Get-FileHash -LiteralPath $source).Hash) { throw "Deployment hash mismatch: $target" }
                    @{path=$target; previous=$before; sha256=$hash}
                }
                Write-JsonFile (Join-Path $script:Run.path 'deployment.json') @($receipt)
            }
            $payload = @('Suit Protocol\SFSE\Plugins\Suit Protocol.dll','Suit Protocol\OSF\SuitProtocol\suitprotocol.osf.json','Suit Protocol\OSF\SuitProtocol\helmet-model-fits.osf.json','Suit Protocol\SFSE\Plugins\SuitProtocol\profiles.json','OSF Animation\SFSE\Plugins\OSF Animation.dll',($settingsMod+'\SFSE\Plugins\OSFSettings.dll'),($script:HarnessModName+'\SFSE\Plugins\OSFTestHarness.dll'))
            Write-JsonFile (Join-Path $script:Run.path 'payload.json') @($payload | ForEach-Object { Get-FileHash (Join-Path $script:ModRoot $_) | Select-Object Path,Hash })
            Write-JsonFile $metadata $script:Run
            $state = Start-TestGame -RequiredTestMods @($script:HarnessModName,$script:AutoLoadModName,$settingsMod,'Suit Protocol','OSF Animation')
            Write-JsonFile $metadata $script:Run
            $state | ConvertTo-Json -Depth 12
        }
        'Status' { Get-GameState | ConvertTo-Json -Depth 12 }
        'Wait' {
            $state = Wait-Observed 'fresh loaded arrival gameplay' { Get-GameState } {
                param($s) $s.loaded -and -not $s.snapshotStale -and $s.menus.Count -eq 0
            } 50
            $tick = $state.tickCount
            Wait-Observed 'arrival gameplay progresses after load' { Get-GameState } {
                param($s) $s.loaded -and -not $s.snapshotStale -and $s.tickCount -gt $tick + 8
            } 10 | ConvertTo-Json -Depth 12
        }
        'Command' {
            if (-not $Commands.Count) { throw 'Commands cannot be empty.' }
            foreach ($command in $Commands) { Invoke-ConsoleCommand $command | ConvertTo-Json -Depth 6 }
            if ($WaitSeconds) { Start-Sleep -Milliseconds ([int]($WaitSeconds * 1000)) }
            Get-GameState | ConvertTo-Json -Depth 12
        }
        'Capture' {
            if ($WaitSeconds) { Start-Sleep -Milliseconds ([int]($WaitSeconds * 1000)) }
            Save-Capture $Name
        }
        'Stop' {
            Stop-TestGame
            Finish-RunArtifacts $Outcome $ResultMessage
            Write-JsonFile $metadata $script:Run
        }
    }
} finally { $lock.Dispose() }
