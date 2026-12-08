#requires -Version 7.2
param(
    [Parameter(Mandatory)][ValidateSet('baseline','candidate')][string]$Variant,
    [Parameter(Mandatory)][ValidatePattern('^[a-zA-Z0-9-]+$')][string]$CaseName,
    [string]$CasesPath = (Join-Path $PSScriptRoot 'cold-helmet-cases.json'),
    [string]$BudgetFile = (Join-Path $PSScriptRoot '../performance-budgets.json'),
    [string]$BenchDirectory,
    [switch]$ImmediateRequest
)
$ErrorActionPreference = 'Stop'
function Get-LogDeltaMs([string]$From, [string]$To) {
    $elapsed = [timespan]::Parse($To) - [timespan]::Parse($From)
    if ($elapsed.TotalHours -lt -23) { $elapsed = $elapsed.Add([timespan]::FromDays(1)) }
    if ($elapsed.TotalHours -gt 23) { $elapsed = $elapsed.Subtract([timespan]::FromDays(1)) }
    return $elapsed.TotalMilliseconds
}
if ($BenchDirectory) {
    $null = . (Join-Path $PSScriptRoot '../../tools/Test-Companion.ps1') -Action Status -BenchDirectory $BenchDirectory
    . (Join-Path $PSScriptRoot 'Harness.ps1') -DefinitionsOnly
} else { . (Join-Path $PSScriptRoot 'Harness.ps1') }
$case = (Get-Content -LiteralPath $CasesPath -Raw | ConvertFrom-Json -AsHashtable)[$CaseName]
if (!$case -or $case.plugin -notmatch '^[\w .()-]+\.(esm|esp)$' -or $case.localFormId -notmatch '^[0-9a-f]{8}$' -or
    !$case.ground -or !$case.worn.Count -or !$case.fitId) { throw "Invalid cold helmet case '$CaseName'." }
$key = (@($case.ground) + @($case.worn | Sort-Object -Unique)) -join '|'
$details = @{ variant=$Variant; caseName=$CaseName; plugin=$case.plugin; ground=$case.ground; worn=$case.worn;
    localFormId=$case.localFormId; assetKey=$key; fitId=$case.fitId; workerMs=$null; measurementComplete=$false;
    immediateRequest=[bool]$ImmediateRequest }
# This scenario owns one boundary immediately before gameplay equip through the final fitted scene.
if ($env:SUIT_PROFILE_WINDOW) { throw 'Run cold equip without SUIT_PROFILE_WINDOW; it owns its native counter boundaries.' }
Start-SuitCheck -Name "cold-equip-$Variant-$CaseName" -Details $details -SourcePath $PSCommandPath -RequireAutomatic
try {
    $session = $result.session
    $result.sessionId = [string]$session.sessionId
    $result.processStartFileTime = [string]$session.processStartFileTime
    $process = Get-OwnedGame
    $result.pid = $process.Id
    $module = $process.Modules | Where-Object ModuleName -eq 'Suit Protocol.dll'
    $payload = @(Read-JsonFile (Join-Path $script:Run.path 'payload.json'))
    $dll = @($payload | Where-Object path -eq $module.FileName)
    $result.dllSha256 = (Get-FileHash -LiteralPath $module.FileName).Hash
    if ($dll.Count -ne 1 -or $dll[0].sha256 -ne $result.dllSha256) { throw 'Loaded module does not match the private candidate.' }
    $fixture = Read-JsonFile (Join-Path $script:FixtureRoot 'fixture.json')
    Assert-FixtureUnchanged $fixture
    $result.seedSha256 = ($fixture.files | Where-Object name -like '*.sfs').sha256
    if ($script:Run.helmetPlugin -eq $case.plugin) { $result.helmetAssets = $script:Run.helmetAssets }
    Copy-Item -LiteralPath $BudgetFile -Destination ($script:SuitCheck.Path + '-budgets.json')
    $limits = (Get-Content -LiteralPath $BudgetFile -Raw | ConvertFrom-Json).live
    $result.worstBudgetMs = $limits.cold_equip_worst_ms
    if ($result.worstBudgetMs -le 0 -or ![double]::IsFinite($result.worstBudgetMs)) { throw 'Invalid live.cold_equip_worst_ms budget.' }

    if ($session.cellFormId -ne 0x002BE3A9) {
        Command 'coc QASmoke'
        $null = Wait-Cell 0x002BE3A9 -AllowMenus
    }
    Command 'cgf "Game.ForceThirdPerson"'
    $null = Wait-Dump 'breathable=true mode=AUTOMATIC'
    $roster = Get-Dump Companion
    if ($roster -match '\[Companion 00005986\] phase=') { Command 'cgf "SuitProtocolFollowerTest.WaitSarah"' }
    $null = Wait-Dump 'no live session; saved binding 00000000' -Kind Companion
    Command 'cgf "SuitProtocolNative.RequestState" false 1 true'
    $null = Wait-PlayerSettled UNSEALED -NoPending

    $local = [Convert]::ToUInt32($case.localFormId,16)
    $mark = Get-LogMark $script:pap
    Command ('cgf "SuitProtocolCompanionTest.ResolveHelmet" "' + $case.plugin + '" ' + $local)
    $idPattern = '\[SuitColdEquip\] plugin=' + [regex]::Escape($case.plugin) + " local=$local armor=(-?\d+)"
    $trace = Wait-Observed 'target plugin resolves to loaded armor form' { Since $mark -File $script:pap } { param($s) $s -match $idPattern } 10
    $idMatch = [regex]::Match($trace,$idPattern,[Text.RegularExpressions.RegexOptions]::IgnoreCase)
    if (!$idMatch.Success -or [int]$idMatch.Groups[1].Value -eq 0) { throw 'The loaded armor form is invalid.' }
    $rawId = [int]$idMatch.Groups[1].Value
    $form = '{0:X8}' -f [BitConverter]::ToUInt32([BitConverter]::GetBytes($rawId))
    $result.formId = $form
    $equipPattern = "\[Runtime\] player helmet equipment changed $form\b"
    $groundPattern = [regex]::Escape($case.ground)
    if ((Read-LiveText $script:log) -match "$equipPattern|\[Proxy\] cloned helmet $form\b|$groundPattern") {
        throw 'This asset has already appeared in this process. Start a fresh fixture for a cold measurement.'
    }
    Command "player.additem $form 1"
    $animationLog = Join-Path $script:Run.logs 'OSF Animation.log'
    $animationMark = Get-LogMark $animationLog
    $null = Read-SuitPerfBoundary
    $mark = Get-LogMark
    if ($ImmediateRequest) {
        Command ('cgf "SuitProtocolCompanionTest.EquipAndRequestHelmet" "' + $case.plugin + '" ' + $local)
    } else { Command "player.equipitem $form" }

    $stamp = '^\[(?<time>\d{2}:\d{2}:\d{2}\.\d{3})\]'
    $readyPattern = if ($case.fitId -eq 'runtime-exact') {
        "\[HelmetFit\] runtime-exact '$groundPattern' <-> '" + [regex]::Escape($case.worn[0]) + "'"
    } else { '(?!)' }
    $readyPattern += "|\[HelmetFit\] geometric worker '" + [regex]::Escape($key) + "' (?<worker>[\d.]+) ms, matched=true"
    $text = Wait-Observed 'uncached fit finished for this ground/worn pair' { Since $mark } {
        param($s) $s -match $equipPattern -and $s -match $readyPattern
    } 30
    $options = [Text.RegularExpressions.RegexOptions]'IgnoreCase,Multiline'
    $equipped = [regex]::Match($text,$stamp + ".*?$equipPattern",$options)
    $ready = [regex]::Match($text,$stamp + ".*?(?:$readyPattern).*$",$options)
    if (!$equipped.Success -or !$ready.Success) { throw 'Could not identify native equip and fit completion times.' }
    $result.fitCompletionLog = $ready.Value.Trim()
    $result.equipToReadyMs = Get-LogDeltaMs $equipped.Groups['time'].Value $ready.Groups['time'].Value
    if ($result.equipToReadyMs -lt 0 -or $result.equipToReadyMs -gt 30000) { throw 'Native fit timestamps fall outside the observed equip window.' }
    if ($ready.Groups['worker'].Success) {
        $result.workerMs = [double]::Parse($ready.Groups['worker'].Value,[cultureinfo]::InvariantCulture)
    }
    foreach ($metric in 'Elapsed','Ready') {
        if ($result.fitCompletionLog -match ("\b" + $metric + '=([\d.]+) ms')) {
            $result["worker${metric}Ms"] = [double]::Parse($Matches[1],[cultureinfo]::InvariantCulture)
        }
    }

    $markScene = $mark
    if (!$ImmediateRequest) {
        $markScene = Get-LogMark
        Command 'cgf "SuitProtocolNative.RequestState" true 1'
    }
    $null = Wait-PlayerSettled SEALED -NoPending
    $events = Since $markScene
    $start = [regex]::Match($events,$stamp + ".*?OSF scene 'suitprotocol\.route\.helmet\.stowed_to_head(?:\.heller)?' -> handle (?<handle>0x(?!00000000)[0-9a-f]+) actor=00000014",$options)
    if (!$start.Success) { throw 'Player failed to start the fitted equip route.' }
    if ($ImmediateRequest) {
        $request = [regex]::Match($events,$stamp + '.*?\[Papyrus\] RequestState\(SEALED, kind 1, instant false\)',$options)
        $result.requestBeforeReady = $request.Success -and $request.Index -lt $ready.Index
        $result.readyBeforeSceneStart = $ready.Index -lt $start.Index
        if (!$request.Success -or ($Variant -eq 'candidate' -and !($result.requestBeforeReady -and $result.readyBeforeSceneStart))) {
            throw 'The candidate must receive its immediate equip request before the fit completes and start the scene after it completes.'
        }
        $result.nativeTiming = @{
            inventory=$equipped.Groups['time'].Value; request=$request.Groups['time'].Value
            fitReady=$ready.Groups['time'].Value; sceneStart=$start.Groups['time'].Value
            inventoryToRequestMs=(Get-LogDeltaMs $equipped.Groups['time'].Value $request.Groups['time'].Value)
            requestToReadyMs=(Get-LogDeltaMs $request.Groups['time'].Value $ready.Groups['time'].Value)
            requestToSceneMs=(Get-LogDeltaMs $request.Groups['time'].Value $start.Groups['time'].Value)
        }
    }
    $result.scene = $start.Groups['handle'].Value
    if ($events -notmatch ("\[HelmetFit\] scene " + $result.scene + ' applied ' + [regex]::Escape($case.fitId) + ' actor=00000014') -or
        $events -notmatch ("\[HelmetAppearance\] applied helmet " + $form + " material swaps to 'OSF_SceneProp'")) {
        throw 'Player scene did not use this equipped armor and its completed fit.'
    }
    $endPattern = '\[Scene\] end id=''suitprotocol\.route\.helmet\.stowed_to_head[^'']*'' handle=' + $result.scene + ' cause=completed'
    $sceneLog = Wait-Observed 'independent OSF scene completion' { Since $animationMark -File $animationLog } {
        param($s) $s -match $endPattern
    } 8
    $result.sceneEnd = [regex]::Match($sceneLog,$endPattern).Value
    $perf = Read-SuitPerfBoundary
    $dump = $script:SuitCheck.Path + '-perf.log'
    $summary = $script:SuitCheck.Path + '-perf.json'
    $perf | Set-Content -LiteralPath $dump
    $output = & python (Join-Path $repo 'tools/Summarize-Performance.py') $dump --window transition --budgets $BudgetFile --output $summary --require-zone sceneEvent
    $summaryExit = $LASTEXITCODE
    if (!(Test-Path -LiteralPath $summary)) { throw ($output -join [Environment]::NewLine) }
    $rows = @(Get-Content -LiteralPath $summary -Raw | ConvertFrom-Json)
    if ($rows.Count -ne 1 -or [regex]::Matches($perf,'\[Perf\] frames \d+, mod time total').Count -ne 1 -or
        [regex]::Matches($perf,'\[Perf\] tick distribution:').Count -ne 1 -or
        [regex]::Matches($perf,'\[Perf\] worst frame:').Count -ne 1) { throw 'Expected exactly one complete native tick distribution.' }
    $result.profile = $rows[0]
    $row = $result.profile
    foreach ($value in @($row.worst_ms,$row.average_ms,$row.p50_ms,$row.p95_ms,$row.p99_ms,$row.zones.sceneEvent.maximum_ms)) {
        if ($null -eq $value -or ![double]::IsFinite($value) -or $value -lt 0) { throw 'Invalid or missing native timing.' }
    }
    if ($row.p50_ms -gt $row.p95_ms -or $row.p95_ms -gt $row.p99_ms -or $row.worst_ms -lt $row.average_ms) { throw 'Invalid native frame distribution.' }
    if ($row.frames -lt $limits.min_frames -or !$row.zones.sceneEvent.calls -or
        !($row.zones.groundGeometryLoad.calls -or $row.zones.runtimeFitSolve.calls)) { throw 'Missing measured cold asset or scene work.' }
    $result.transitionFailures = @($output | Where-Object { $_ -match '^FAIL ' })
    if ($summaryExit -and (!$result.transitionFailures.Count -or
        @($result.transitionFailures | Where-Object { $_ -notmatch 'worst_ms [\d.]+, limit [\d.]+$|sceneEvent max [\d.]+ ms exceeds [\d.]+ ms$' }).Count)) {
        throw ($output -join [Environment]::NewLine)
    }
    $spikeThreshold = [regex]::Match($perf,'spikes\(>=([\d.]+) ms\)')
    if (!$spikeThreshold.Success) { throw 'Native spike threshold missing.' }
    $spikeLimit = [double]::Parse($spikeThreshold.Groups[1].Value,[cultureinfo]::InvariantCulture)
    $result.underBudget = $row.worst_ms -lt $result.worstBudgetMs -and
        $row.zones.sceneEvent.maximum_ms -lt $result.worstBudgetMs -and
        ($spikeLimit -ne $result.worstBudgetMs -or $row.spikes -eq 0) -and ($Variant -eq 'baseline' -or !$summaryExit)
    $result.measurementComplete = $true
    Record 'uncached-fit-and-completed-equip-measured-in-one-window'
    if ($Variant -eq 'candidate' -and !$result.underBudget) {
        throw "Cold equip exceeded its strict $($result.worstBudgetMs) ms budget: tick $($row.worst_ms), callback $($row.zones.sceneEvent.maximum_ms)."
    }
} catch { Set-SuitCheckFailure $_; throw } finally { Complete-SuitCheck }
