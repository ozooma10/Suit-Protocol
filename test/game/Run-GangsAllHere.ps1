#requires -Version 7.2
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'Harness.ps1')
Start-SuitCheck -Name 'gangs-all-here-party' -RequireAutomatic -SourcePath $PSCommandPath

function Fixture([string]$FunctionName) { Command ('cgf "SuitProtocolFollowerTest.' + $FunctionName + '"') }
function PartyState([int]$Phase, [string]$Cell) {
    Wait-Observed "both followers in phase $Phase in $Cell" { Get-Dump Companion } {
        param($s)
        $extra = " fitted=true reconcile=false releasing=false automatic=true cell=$Cell"
        (Test-CompanionSettled $s $Phase '00005986' $extra) -and (Test-CompanionSettled $s $Phase '000059A9' $extra)
    } 45
}
function BringParty {
    Command @('00005986.moveto player -1.2 2 0','000059A9.moveto player 1.2 2 0')
}
function TraceParty([string]$Expected) {
    $mark = Get-LogMark $pap
    Fixture 'TraceParty'
    $trace = Wait-Observed 'loaded TGAH master and quest follower roster' { Since $mark -File $pap } {
        param($s) $s -match ('\[SuitPartyTest\] TGAH=True ' + $Expected)
    } 15
    @($trace -split '\r?\n' | Where-Object { $_ -match '\[SuitPartyTest\]' })[-1]
}
function AssertPartyMotion([int]$Mark, [string]$Route) {
    $interval = Since $Mark
    foreach ($actor in '00005986','000059A9') {
        if ($interval -notmatch ("OSF scene '[^']*$Route[^']*' -> handle 0x(?!00000000)[0-9a-f]+ actor=$actor")) {
            throw "Missing $Route scene for $actor during this transition."
        }
    }
}
try {
    if ($script:Run.gangsAllHere -ne 'Aurie_TheGangsAllHere.esm') { throw 'Start the private profile with -GangsAllHere.' }
    $result.plugin = $script:Run.gangsAllHere
    $result.candidate = (Read-JsonFile (Join-Path $script:Run.path 'payload.json'))[0].sha256
    $result.initialRoster = TraceParty 'active=[0-9]+ '
    Command @('cgf "Game.ForceThirdPerson"','coc CityCydoniaMainLevel')
    $null = Wait-Cell 0x2B3DA2 -AllowMenus
    foreach ($form in '001E2B17','001E2B18','001E2B19') {
        Command @("player.additem $form 1","player.equipitem $form")
    }
    Command 'player.setav 000B120B 1'
    Command @('00005986.moveto player -1.2 2 0','00005986.additem 00104632 1','00005986.equipitem 00104632','00005986.additem 002452A1 1','00005986.equipitem 002452A1','00005986.additem 00104631 1','00005986.equipitem 00104631')
    if ($result.initialRoster -match 'Sarah=-1') { Fixture 'FollowSarah' }
    $null = Wait-CompanionSettled 0 -Actor '00005986' -Timeout 40
    # Exercise TGAH's override of the companion role for both recruits.
    Fixture 'FollowAndreja'
    BringParty
    $null = PartyState 0 '002B3DA2'
    $result.bothFollowing = TraceParty 'active=2 Sarah=[01] Andreja=[01]'
    Record 'TGAH-retained-both-active-companions'

    $mark = Get-LogMark
    Command '002B3BC7.activate player'
    $null = Wait-Cell 0x2C7792 -AllowMenus
    BringParty
    $null = PartyState 2 '002C7792'
    AssertPartyMotion $mark 'stowed_to_head'
    Record 'both-equipped-on-Mars' $mark
    $null = Save-Capture ($attempt + '-party-on-Mars')

    $mark = Get-LogMark
    Command '002DC7E0.activate player'
    $null = Wait-Cell 0x2B3DA2 -AllowMenus
    BringParty
    $null = PartyState 0 '002B3DA2'
    AssertPartyMotion $mark 'head_to_stowed'
    Record 'both-removed-helmets-inside-Cydonia' $mark
    $null = Save-Capture ($attempt + '-party-inside-Cydonia')

    $save = 'SPGangParty' + [guid]::NewGuid().ToString('N')
    Save-PrivateGame $save
    Fixture 'WaitSarah'
    $null = Wait-Observed 'Sarah waiting and released while Andreja follows' { Get-Dump Companion } {
        param($s) $s -match '\[Follower\] state=2 actor=00005986' -and $s -notmatch '\[Companion 00005986\] phase=' -and (Test-CompanionSettled $s 0 '000059A9')
    } 30
    $result.waiting = TraceParty 'active=1 Sarah=-1 Andreja=0'
    Record 'waiting-released-only-Sarah'

    $mark = Get-LogMark
    Command ('load ' + $save)
    $null = Wait-Observed 'restored both saved sessions' { Since $mark } {
        param($s) $s -match '\[Companion 00005986\] restored automatic' -and $s -match '\[Companion 000059A9\] restored automatic'
    } 55
    $null = PartyState 0 '002B3DA2'
    $result.afterLoad = TraceParty 'active=2 Sarah=[01] Andreja=[01]'
    Record 'both-saved-followers-restored'

    Command 'cgf "OSFSettings.SetEnum" "osf.suit-protocol" "mode" "manual"'
    $null = Wait-Dump 'mode=MANUAL'
    $null = Wait-PlayerSettled 'UNSEALED' -NoPending
    $null = PartyState 0 '002B3DA2'
    foreach ($step in @(@{phase=2; route='stowed_to_head'}, @{phase=0; route='head_to_held'})) {
        $mark = Get-LogMark
        Command 'cgf "SuitProtocolNative.ToggleManual"'
        $null = PartyState $step.phase '002B3DA2'
        AssertPartyMotion $mark $step.route
        Record ("manual-party-"+$step.route) $mark
    }
    Command 'cgf "OSFSettings.SetEnum" "osf.suit-protocol" "mode" "automatic"'
    $null = Wait-Dump 'mode=AUTOMATIC'
    Fixture 'DismissAndreja'
    $null = Wait-Observed 'Andreja released while Sarah follows' { Get-Dump Companion } {
        param($s) $s -notmatch '\[Companion 000059A9\] phase=' -and (Test-CompanionSettled $s 0 '00005986')
    } 30
    $result.afterDismissal = TraceParty 'active=1 Sarah=0 Andreja=-1'
    Record 'dismissal-released-only-Andreja'
    Assert-FixtureUnchanged (Read-JsonFile (Join-Path $script:FixtureRoot 'fixture.json'))
    $result.outcome = 'passed'
} catch { Set-SuitCheckFailure $_; throw } finally { Complete-SuitCheck }
