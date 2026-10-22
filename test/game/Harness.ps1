#requires -Version 7.2
param(
    [ValidateSet('Companion','Arrival')][string]$FixtureBackend = 'Companion',
    [switch]$DefinitionsOnly
)
$ErrorActionPreference = 'Stop'
$repo = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../..'))
# Dot-source here, in the caller's script scope, so the fixture's functions and
# ownership configuration survive. Start-SuitCheck acquires the lasting lease.
if (-not $DefinitionsOnly) {
    $null = . (Join-Path $repo "tools/Test-$FixtureBackend.ps1") -Action Status
}

function Start-SuitCheck {
    param(
        [Parameter(Mandatory)][string]$Name,
        [hashtable]$Details = @{},
        [int]$FreshSeconds = 0,
        [switch]$AllowMenus,
        [uint32]$ExpectedCell = 0,
        [switch]$RequireAutomatic,
        [uint32]$RequireCell = 0,
        [string]$SourcePath
    )
    if ((Test-Path variable:script:SuitCheck) -and $script:SuitCheck -and $script:SuitCheck.Lease) { throw 'A Suit check already owns the runner.' }
    $script:log = Join-Path $script:Run.logs 'Suit Protocol.log'
    $script:pap = Join-Path $script:GameDocuments 'Logs/Script/Papyrus.0.log'
    $script:attempt = Get-Date -Format 'HHmmssfff'
    $script:result = @{outcome='running'; visualReview='pending'; checks=@();
        sourceRevision=(git -C $repo rev-parse HEAD); startedAt=[DateTimeOffset]::UtcNow.ToString('o')}
    foreach ($key in $Details.Keys) { $script:result[$key] = $Details[$key] }
    $lease = [IO.File]::Open((Join-Path $script:HarnessRoot 'state/runner.lock'), 'OpenOrCreate', 'ReadWrite', 'None')
    try {
        $script:startLine = Get-LogMark
        if ($RequireAutomatic) {
            if (-not $script:Run.automaticCompanion) { throw 'Start a fresh fixture with -Automatic first.' }
            $settingsLog = Join-Path $script:Run.logs 'OSF Settings.log'
            if ((Read-LiveText $settingsLog) -notmatch [regex]::Escape($script:Run.settingsValues)) {
                throw 'Private Settings isolation not confirmed.'
            }
        }
        if ($SourcePath -or $RequireCell) {
            $script:result.session = Get-GameState
            if ($RequireCell -and (-not $script:result.session.loaded -or $script:result.session.snapshotStale -or
                    $script:result.session.cellFormId -ne $RequireCell)) { throw 'Fresh expected fixture cell required.' }
        }
        if ($SourcePath) {
            $destination = Join-Path $script:Run.path ($script:attempt + '-' + [IO.Path]::GetFileName($SourcePath))
            Copy-Item -LiteralPath $SourcePath -Destination $destination -Force
        }
        $script:SuitCheck = @{Name=$Name; Result=$script:result; Lease=$lease; StartLine=$script:startLine;
            Path=(Join-Path $script:Run.path ($script:attempt + '-' + $Name));
            FreshSeconds=$FreshSeconds; AllowMenus=[bool]$AllowMenus; ExpectedCell=$ExpectedCell}
    } catch { $lease.Dispose(); throw }
}

function Command([string[]]$Text, [double]$Wait = 0) {
    foreach ($item in $Text) {
        if ($script:SuitCheck.FreshSeconds) {
            $null = Wait-Observed 'fresh gameplay before command' { Get-GameState } {
                param($state)
                $state.loaded -and -not $state.snapshotStale -and
                    ($script:SuitCheck.AllowMenus -or $state.menus.Count -eq 0) -and
                    (-not $script:SuitCheck.ExpectedCell -or $state.cellFormId -eq $script:SuitCheck.ExpectedCell)
            } $script:SuitCheck.FreshSeconds
        }
        $null = Invoke-ConsoleCommand $item
    }
    if ($Wait -gt 0) { Start-Sleep -Milliseconds ([int]($Wait * 1000)) }
}

# The game keeps its logs open for writing; File.ReadAll* requests read-only
# sharing and fails with a sharing violation while the game runs.
function Read-LiveText([string]$File) {
    $stream = [IO.FileStream]::new($File, [IO.FileMode]::Open, [IO.FileAccess]::Read,
        [IO.FileShare]::ReadWrite -bor [IO.FileShare]::Delete)
    try { ([IO.StreamReader]::new($stream)).ReadToEnd() } finally { $stream.Dispose() }
}

function Read-LiveLines([string]$File) {
    $text = Read-LiveText $File
    # Unary comma keeps zero- and one-line results as arrays for .Length callers.
    if (-not $text) { return ,[string[]]@() }
    # Match File.ReadAllLines: a final line terminator does not add an empty line.
    return ,[string[]]($text -replace '\r?\n\z', '' -split '\r?\n')
}

# One signature for both logs. -Lines supports per-line assertions without
# creating a second helper or changing the default text-returning contract.
function Since([int]$Line, [string]$File = $script:log, [switch]$Lines) {
    $all = Read-LiveLines $File
    # A truncated/rotated log has no lines beyond the old mark yet.
    $tail = if ($Line -ge $all.Length) { @() } else { $all[[Math]::Max(0, $Line)..($all.Length - 1)] }
    if ($Lines) { return $tail }
    return $tail -join "`n"
}

function Get-LogMark([string]$File = $script:log) { (Read-LiveLines $File).Length }

function Test-DumpComplete([string]$Text, [string]$Kind) {
    $protocol = $Text -match '\[EnvironmentProbe\] safeAirlockInterior='
    $companion = $Text -match '\[CompanionDump\] end'
    switch ($Kind) {
        Protocol { $protocol }
        Companion { $companion }
        Both { $protocol -and $companion }
    }
}

function Get-Dump([ValidateSet('Protocol','Companion','Both')][string]$Kind = 'Protocol') {
    $mark = Get-LogMark
    if ($Kind -in 'Protocol','Both') { Command 'cgf "SuitProtocolNative.DebugDumpProtocol"' }
    if ($Kind -in 'Companion','Both') { Command 'cgf "SuitProtocolNative.DebugDumpCompanion"' }
    Wait-Observed "$Kind dump completed" { Since $mark } { param($s) Test-DumpComplete $s $Kind } 8
}

function Wait-Dump([string]$Pattern, [int]$Timeout = 30,
                   [ValidateSet('Protocol','Companion','Both')][string]$Kind = 'Protocol') {
    Wait-Observed $Pattern { Get-Dump $Kind } { param($s) $s -match $Pattern } $Timeout
}

function Test-PlayerSettled([string]$Text, [string]$State, [switch]$NoPending) {
    $Text -match "phase=$State stable=$State desired=$State visual=$State.*active=false helmetHold=false" -and
        (-not $NoPending -or $Text -match '\[ProtocolDump\] pending=NONE')
}

function Wait-PlayerSettled([ValidateSet('SEALED','UNSEALED')][string]$State,
                            [int]$Timeout = 30, [switch]$NoPending) {
    Wait-Observed "player settled $State" { Get-Dump } { param($s) Test-PlayerSettled $s $State -NoPending:$NoPending } $Timeout
}

function Test-CompanionSettled([string]$Text, [int]$Phase, [string]$Actor = '00005986', [string]$Extra = '') {
    $desired = if ($Phase -eq 2) { 1 } else { 0 }
    $Text -match ("\[Companion $Actor\] phase=$Phase desired=$desired scene=0 hold=0 loaded=true" + $Extra)
}

function Wait-CompanionSettled([int]$Phase, [int]$Timeout = 30, [string]$Actor = '00005986', [string]$Extra = '') {
    Wait-Observed "companion settled $Phase" { Get-Dump Companion } { param($s) Test-CompanionSettled $s $Phase $Actor $Extra } $Timeout
}

function Wait-Cell([uint32]$Cell, [int]$Timeout = 40, [switch]$AllowMenus, [switch]$Different) {
    Wait-Observed ('fresh cell {0:X8}' -f $Cell) { Get-GameState } {
        param($s) $s.loaded -and -not $s.snapshotStale -and (($s.cellFormId -eq $Cell) -ne [bool]$Different) -and
            ($AllowMenus -or $s.menus.Count -eq 0)
    } $Timeout
}

function Assert-FixtureUnchanged($Fixture) {
    foreach ($file in $Fixture.files) {
        $source = Join-Path (Split-Path $Fixture.sourceSave -Parent) $file.name
        if ((Get-FileHash -LiteralPath $source).Hash -ne $file.sha256) { throw "Source fixture changed: $source" }
    }
}

function Save-PrivateGame([string]$Name) {
    Command ('save ' + $Name)
    $null = Wait-Observed 'private save and sidecar' {
        @(Get-ChildItem -LiteralPath $script:SaveRoot -Filter ($Name + '.*') | Select-Object Name, Extension, Length)
    } {
        param($files)
        @($files | Where-Object { $_.Extension -eq '.sfs' -and $_.Length -gt 0 }).Count -eq 1 -and
        @($files | Where-Object { $_.Extension -eq '.osf' -and $_.Length -gt 0 }).Count -eq 1
    } 15
}

function ConvertTo-PapyrusInt([uint32]$Form) { [BitConverter]::ToInt32([BitConverter]::GetBytes($Form), 0) }

function Get-ShipSample([switch]$Companion) {
    $mark = Get-LogMark $script:pap
    Command 'cgf "SuitProtocolShipTest.Sample"'
    Wait-Observed 'ship fixture sample' { Since $mark -File $script:pap } {
        param($s) $s -match '\[SuitShipTest\] cell=' -and (-not $Companion -or $s -match '\[SuitShipCompanion\] cell=')
    } 8
}

function Get-HomeShipPattern {
    'currentShip=\[SpaceshipReference <[^\r\n]*?\((?<ship>[0-9A-F]{8})\)>\] home=\[SpaceshipReference <[^\r\n]*?\(\k<ship>\)>\]'
}

function Get-Clearance([uint32]$Door, [int]$Timeout = 8) {
    $mark = Get-LogMark $script:pap
    Command ('cgf "SuitProtocolApproachProbe.Clearance" ' + (ConvertTo-PapyrusInt $Door))
    Wait-Observed 'door clearance' { Since $mark -File $script:pap } { param($s) $s -match '\[SuitDoorPoint\]' } $Timeout
}

function Get-SceneStartGap([string]$Evidence, [string]$Route, [double]$Minimum = 1.99, [double]$Maximum = 3.5) {
    $starts = [regex]::Matches($Evidence, ('(?m)^\[(\d\d:\d\d:\d\d\.\d\d\d)\].*OSF scene .*' + $Route + '.* -> handle 0x(?!00000000)[0-9a-f]+ actor=(00000014|00005986)'))
    $player = $starts | Where-Object { $_.Groups[2].Value -eq '00000014' } | Select-Object -First 1
    $companion = $starts | Where-Object { $_.Groups[2].Value -eq '00005986' } | Select-Object -First 1
    if (-not $player -or -not $companion) { throw 'Both scene starts were not observed.' }
    $gap = ([TimeSpan]::Parse($companion.Groups[1].Value) - [TimeSpan]::Parse($player.Groups[1].Value)).TotalSeconds
    if ($gap -lt 0) { $gap += 86400 }
    if ($gap -lt $Minimum -or $gap -gt $Maximum) { throw "Unexpected scene start gap: $gap seconds." }
    $gap
}

function Write-SuitObservation([string]$Name, [string]$Text) {
    Add-Content -LiteralPath ($script:SuitCheck.Path + '-observations.jsonl') -Value (@{
        at=[DateTimeOffset]::Now.ToString('o'); name=$Name; text=$Text
    } | ConvertTo-Json -Compress)
}

function Assert-SuitObservation([string]$Name, [bool]$Passed, [string]$Evidence) {
    Write-SuitObservation $Name $Evidence
    if (-not $Passed) { throw "FAILED: $Name" }
    Record $Name
}

function Get-HelmetCases([string]$Path, [string]$Sex, [int]$Skip = 0, [int]$Count = 100) {
    $state = Get-GameState
    if (-not $state.loaded -or $state.snapshotStale -or $state.cellFormId -ne 0x2BE3A9) { throw 'Owned loaded QASmoke fixture required.' }
    if ($Sex -eq 'female') {
        $proof = Read-JsonFile (Join-Path $script:Run.path 'female-fixture.json')
        if (-not $proof -or $proof.observedSex -ne 1 -or $proof.sessionId -ne $state.sessionId) { throw 'Current-session female fixture proof required.' }
    }
    $cases = @([IO.File]::ReadAllText($Path) | ConvertFrom-Json | Select-Object -Skip $Skip -First $Count)
    if ($cases | Where-Object { $_.formId -eq '0001754F' -or $_.editorId -match 'Mark1' }) { throw 'Mark I is excluded.' }
    Copy-Item -LiteralPath $Path -Destination $script:Run.path -Force
    $cases
}

function Record([string]$Name, [int]$Line = -1) {
    $script:SuitCheck.Result.checks += $Name
    if ($Line -ge 0) {
        Since $Line | Set-Content -LiteralPath (Join-Path $script:Run.path ($Name + '.log'))
        Write-JsonFile ($script:SuitCheck.Path + '.json') $script:SuitCheck.Result
    }
    Write-Host "PASS: $Name"
}

function Set-SuitCheckFailure($Failure) {
    $script:SuitCheck.Result.outcome = 'failed'
    $script:SuitCheck.Result.error = $Failure.ToString()
}

function Complete-SuitCheck([scriptblock]$Cleanup) {
    $check = $script:SuitCheck
    try {
        $cleanupFailure = $null
        try { if ($Cleanup) { . $Cleanup } }
        catch { $cleanupFailure = $_; Set-SuitCheckFailure $_ }
        if ($check.Result.outcome -eq 'running') { $check.Result.outcome = 'passed' }
        $check.Result.finishedAt = [DateTimeOffset]::UtcNow.ToString('o')
        Write-JsonFile ($check.Path + '.json') $check.Result
        Since $check.StartLine | Set-Content -LiteralPath ($check.Path + '.log')
        Add-Evidence $check.Name $check.Result.outcome $check.Result
        if ($cleanupFailure) { throw $cleanupFailure }
    } catch {
        Set-SuitCheckFailure $_
        throw
    } finally {
        $check.Lease.Dispose()
        $check.Lease = $null
    }
}

function Wait-Trajectory([string]$Label, [int]$Mark, [string]$File = $script:pap,
                         [switch]$Native, [int]$Timeout = 20, [int]$Interval = 200, [switch]$PassThru) {
    $timer = [Diagnostics.Stopwatch]::StartNew()
    $samples = [Collections.Generic.List[object]]::new()
    do {
        $samples.Add(@{elapsed=$timer.Elapsed.TotalSeconds; state=(Get-GameState)})
        $progress = Since $Mark -File $File
        if ($Native -and $progress -match '\[ApproachTest\] (rejected|cancelled)') { throw 'Native fixture path rejected or cancelled.' }
        $end = if ($Native) { '\[ApproachTest\] done' } else { '\[SuitPath\] done=' + [regex]::Escape($Label) }
        if ($progress -match $end) { break }
        if ($timer.Elapsed.TotalSeconds -gt $Timeout) { throw "Path timed out: $Label" }
        Start-Sleep -Milliseconds $Interval
    } while ($true)
    Write-JsonFile (Join-Path $script:Run.path ($script:attempt + '-' + $Label + '-positions.json')) @($samples)
    if ($PassThru) { $samples }
}
