#requires -Version 7.2
[CmdletBinding()]
param([switch]$Interactive)
if (-not $Interactive) { throw 'Menu and hotkey acceptance requires explicit -Interactive.' }
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'Harness.ps1') > $null
. (Join-Path $script:HarnessRoot 'scenarios/SettingsSmoke.ps1')
$TranslationRegistration = $false
Start-SuitCheck -Name 'simplified-settings' -SourcePath $PSCommandPath -RequireAutomatic -RequireCell 0x2BE3A9

function Send-Key([int]$VirtualKey, [int]$HoldMs = 80) {
    # This explicitly interactive scenario may regain its owned game window.
    # Background scenarios retain the harness's no-focus-recovery contract.
    $null = Invoke-Input 'focus'
    $null = Invoke-Input 'key' @('--vk', [string]$VirtualKey, '--hold-ms', [string]$HoldMs)
}

function Capture-Suit([string]$Name) {
    # WGC can capture the owned, rendering game without foreground ownership.
    $interactiveBefore = $script:AllowInteractive
    try { $script:AllowInteractive = $false; Save-Capture $Name }
    finally { $script:AllowInteractive = $interactiveBefore }
}

function Open-SuitMenu {
    $state = Get-SettingsState
    if (-not $state.menuOpen) { $null = Open-Settings }
    if ((Wait-SettingsReady).ui.mod -ne 'osf.suit-protocol') {
        $null = Select-SettingsRow 'osf.suit-protocol'
        Send-SettingsAction 'Accept'
        $null = Wait-Observed 'Suit Protocol page opened' { Get-SettingsState } {
            param($s) $s.ui.mod -eq 'osf.suit-protocol' -and -not $s.ui.refreshing
        } 10
    }
    Wait-SettingsReady
}

function Change-SuitSetting([string]$Key, [string]$Action, $Expected) {
    $null = Open-SuitMenu
    $state = Select-SettingsRow 'osf.suit-protocol' $Key
    if (-not $state.ui.editingPanel) {
        Send-SettingsAction 'Accept'
        $null = Wait-Observed 'setting panel editable' { Get-SettingsState } { param($s) $s.ui.editingPanel } 5
    }
    Send-SettingsAction $Action
    $state = Wait-Observed "displayed $Key = $Expected" { Get-SettingsState } {
        param($s) $s.ui.selection.key -eq $Key -and $s.ui.selection.value -ceq $Expected -and -not $s.ui.refreshing
    } 8
    $saved = Read-JsonFile (Join-Path $script:Run.settingsValues 'osf.suit-protocol.json')
    Assert-Test ($saved.values[$Key] -ceq $Expected) "$Key saved to private values" $saved
    Close-Settings
}

function Helmet-Dump {
    $mark = Get-LogMark
    Command 'cgf "SuitProtocolNative.DebugDumpHelmet"'
    Wait-Observed 'helmet proxy diagnostic' { Since $mark } { param($s) $s -match '\[Proxy\] diagnostic: proxy=' } 8
}

try {
    $null = Invoke-Input 'focus'
    $baseline = Get-SettingsState
    Assert-Test ($baseline.valuesDirectory -eq $script:Run.settingsValues) 'Private settings isolation is active'
    $state = Open-SuitMenu
    $expectedKeys = @('mode','companion.enabled','proxy.enabled','toggle','holdHelmet')
    Assert-Test (($state.ui.rows.key -join '|') -ceq ($expectedKeys -join '|')) 'Exactly the five simplified controls are rendered' $state.ui.rows
    Assert-Test (@($state.ui.rows | Where-Object group -ne 'General').Count -eq 0) 'All controls are in General'
    Write-JsonFile (Join-Path $script:Run.path ($attempt + '-simplified-menu.json')) $state
    $null = Capture-Suit ($attempt + '-simplified-menu')
    $toggle = @($state.ui.rows | Where-Object key -eq 'toggle')[0]
    if ($toggle.value -notmatch '^F(\d+)$') { throw 'This fixture requires an existing function-key Toggle helmet binding.' }
    $toggleKey = 111 + [int]$Matches[1]
    $holdBefore = @($state.ui.rows | Where-Object key -eq 'holdHelmet')[0].value
    Close-Settings
    Command 'cgf "Game.ForceThirdPerson"'
    Command 'player.setav 000B120B 1'
    Command 'cgf "SuitProtocolFollowerTest.FollowSarah"'
    $null = Wait-PlayerSettled 'UNSEALED' -NoPending
    $null = Wait-CompanionSettled 0
    Record 'five-visible-controls'

    Change-SuitSetting 'mode' 'Right' 'manual'
    $null = Wait-Dump 'mode=MANUAL'
    $null = Wait-CompanionSettled 0
    Record 'manual-mode-keeps-active-companion'
    Change-SuitSetting 'mode' 'Left' 'automatic'
    $null = Wait-Dump 'mode=AUTOMATIC'
    $null = Wait-CompanionSettled 0
    Record 'automatic-mode-keeps-active-companion'

    Change-SuitSetting 'companion.enabled' 'Accept' $false
    $null = Wait-Dump 'no live session; saved binding 00000000' -Kind Companion
    Record 'companion-off-releases-presentation'
    Change-SuitSetting 'companion.enabled' 'Accept' $true
    $null = Wait-CompanionSettled 0
    Record 'companion-on-resumes-automatic-handling'

    Change-SuitSetting 'proxy.enabled' 'Accept' $false
    $null = Wait-Observed 'hip proxy removed' { Helmet-Dump } { param($s) $s -match 'diagnostic: proxy=absent' } 8
    $null = Capture-Suit ($attempt + '-hip-disabled')
    Record 'hip-display-off-removes-clone'
    Change-SuitSetting 'proxy.enabled' 'Accept' $true
    $null = Wait-Observed 'hip proxy restored' { Helmet-Dump } { param($s) $s -match 'diagnostic: proxy=present location=stow desiredVisible=true' } 8
    $null = Capture-Suit ($attempt + '-hip-enabled')
    Record 'hip-display-on-restores-clone'

    $null = Open-SuitMenu
    foreach ($key in @('toggle','holdHelmet')) {
        $row = Select-SettingsRow 'osf.suit-protocol' $key
        $before = $row.ui.selection.value
        Begin-NativeCapture
        Send-Key 27
        $state = Wait-Observed 'binding capture cancelled' { Get-SettingsState } { param($s) -not $s.ui.capture.active } 8
        Assert-Test ($state.ui.selection.value -ceq $before) "$key capture cancellation preserves its binding"
    }
    Record 'both-hotkey-editors-open-and-cancel'

    # Native bindings live outside private Settings values. Restore these exact
    # bytes after stopping this owned game, using the recorded backup manifest.
    $controls = Join-Path $script:GameDocuments 'ControlMap_Custom.txt'
    $backup = Join-Path $script:Run.path ($attempt + '-ControlMap_Custom.before.txt')
    $manifest = Join-Path $script:Run.path ($attempt + '-controls-backup.json')
    $existed = Test-Path -LiteralPath $controls
    $originalHash = if ($existed) { (Get-FileHash -LiteralPath $controls).Hash } else { $null }
    if ($existed) { Copy-Item -LiteralPath $controls -Destination $backup }
    Write-JsonFile $manifest @{path=$controls; backup=$backup; existed=$existed; sha256=$originalHash; restoreAfterOwnedGameExit=$true}
    $result.controlsBackup = $manifest
    $holdKey = [int](Get-SettingsState).freeTestKey
    Assert-Test ($holdKey -gt 0 -and $holdKey -lt 255 -and $holdKey -ne $toggleKey) 'Unused temporary hold key is available' $holdKey
    $null = Select-SettingsRow 'osf.suit-protocol' 'holdHelmet'
    Begin-NativeCapture
    Send-Key $holdKey
    $state = Wait-Observed 'hold binding saved' { Get-SettingsState } {
        param($s) -not $s.ui.capture.active -and -not $s.ui.capture.saving -and
            $s.ui.selection.key -eq 'holdHelmet' -and $s.ui.selection.value -ne $holdBefore -and $s.ui.status -eq 'Binding saved.'
    } 10
    $result.temporaryHoldKey = $holdKey
    Close-Settings
    Record 'hold-hotkey-binding-saves'

    Change-SuitSetting 'mode' 'Right' 'manual'
    $null = Wait-Dump 'mode=MANUAL'
    if ((Get-Dump) -match 'blocker=WEAPON_DRAWN') { Send-Key 82 1000 }
    $null = Wait-Dump 'availability=AVAILABLE blocker=NONE'
    $line = Get-LogMark
    Send-Key $toggleKey
    $null = Wait-PlayerSettled 'SEALED' -NoPending
    $null = Wait-CompanionSettled 2
    $result.manualEquipGapSeconds = Get-SceneStartGap (Since $line) 'stowed_to_head' 0.34 2.0
    $line = Get-LogMark
    Send-Key $toggleKey
    $null = Wait-PlayerSettled 'UNSEALED' -NoPending
    $null = Wait-CompanionSettled 0
    $result.manualRemovalGapSeconds = Get-SceneStartGap (Since $line) 'head_to_held' 0.34 2.0
    Record 'toggle-hotkey-animates-both-actors'

    $line = Get-LogMark
    Send-Key $holdKey
    $null = Wait-Dump 'helmetHold=true holdHandle=[1-9]'
    $null = Capture-Suit ($attempt + '-hold-hotkey-active')
    Send-Key $holdKey
    $null = Wait-Dump 'helmetHold=false holdHandle=0'
    Assert-Test ((Since $line) -match '\[Command\] ToggleHelmetHold') 'Bound hold hotkey dispatched to Suit Protocol'
    Record 'hold-hotkey-gesture-completes'

    Command 'coc CityCydoniaMainLevel'
    $null = Wait-Cell 0x2B3DA2 -AllowMenus
    $null = Wait-Dump 'breathable=true mode=MANUAL'
    Command '002B3BC7.activate player'
    $null = Wait-Cell 0x2C7792 -AllowMenus
    $null = Wait-Dump 'breathable=false mode=MANUAL'
    $null = Wait-PlayerSettled 'SEALED' -NoPending
    $line = Get-LogMark
    Send-Key $toggleKey
    $null = Wait-Observed 'manual removal rejected on Mars' { Since $line } {
        param($s) $s -match '\[Command\] manual removal requires confirmed safe air'
    } 8
    $dump = Wait-PlayerSettled 'SEALED' -NoPending
    Assert-Test ((Since $line) -notmatch 'OSF scene .*head_to_(held|stowed)') 'Built-in exposure guard refuses manual removal'
    Record 'exposure-guard-enabled-without-a-setting'
    Command 'coc QASmoke'
    $null = Wait-Cell 0x2BE3A9 -AllowMenus
    Command '00005986.moveto player 1.5 2 0'
    $null = Wait-Dump 'breathable=true mode=MANUAL'
    Change-SuitSetting 'mode' 'Left' 'automatic'
    $dump = Wait-PlayerSettled 'UNSEALED' -NoPending
    $null = Wait-CompanionSettled 0

    $state = Open-SuitMenu
    Assert-Test (@($state.ui.rows | Where-Object { $_.key -eq 'mode' -and $_.value -eq 'automatic' }).Count -eq 1) 'Reopening retains Automatic mode'
    Assert-Test (@($state.ui.rows | Where-Object { $_.key -in @('companion.enabled','proxy.enabled') -and $_.value -eq $true }).Count -eq 2) 'Reopening retains companion and hip display defaults'
    Close-Settings
    $null = Capture-Suit ($attempt + '-automatic-defaults-restored')
    Record 'defaults-restored-and-menu-reopens'
    $result.outcome = 'passed-menu-and-gameplay'
} catch {
    Set-SuitCheckFailure $_
    try { Write-JsonFile (Join-Path $script:Run.path ($attempt + '-menu-failure.json')) (Get-SettingsState); $null = Capture-Suit ($attempt + '-menu-failure') } catch { Write-Warning $_ }
    throw
} finally { Complete-SuitCheck }
