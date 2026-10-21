# Companion acceptance — 2026-10-20

Historical first run. The indoor worn-helmet endpoint below was subsequently
fixed; see the [visibility retest](COMPANION_VISIBILITY_ACCEPTANCE.md) for the
new build, seven passing state/lifecycle groups and remaining removal-handoff issue.

Result: **visual acceptance failed; scoped state and lifecycle checks passed**.
Sarah's native indoor outfit hides the worn helmet while Suit Protocol reports
her as sealed. Do not add automatic companion behavior on the assumption that
the visible helmet cycle is already correct.

## Fixture and build

- Starfield 1.16.244.0, private process 22796, native session
  `20BDFD46-33E0-4621-AE56-1198FCF7931E`.
- A copy of the user's explicitly prepared Save6, with matching `.osf` sidecar;
  the source Default-profile save was not used as a write target.
- Sarah reference `00005986`, NPC-only Constellation helmet `00104632`.
  Player helmet `001E2B17`; both resolve fit `bafccd400b70`.
- DLL SHA-256:
  `1FE3F1567EAD11D236F89230B37E1D12E7CB36E74168F442106793E9F2177CCF`.
  This is the deployed companion prototype, not a new native build.
- Native mailbox commands and WGC captures through `tools/Test-Companion.ps1`;
  no keyboard/mouse automation. The user watched the game.
- Artifacts: `build/companion-acceptance/artifacts/20261020-234809-240-SuitCompanion/`.
  The directory retains command receipts, logs, screenshots, fixture hashes and
  the unique motion-save name and hashes. Directory timestamps are UTC.

The original Default-profile game did not load the harness. The private launcher
was added and successfully launched the user's new save. The first test-only
follower lookup checked only playable helmet `001E2B17`; Sarah actually wears
`00104632`. Direct reference binding succeeded. The helper now recognizes both
forms and compiles; the corrected helper was not reloaded into this running VM.

## Observed checks

| Check | Result and evidence |
| --- | --- |
| Exposed-air removal | Passed. On Chawla, Sarah rejected removal through her native environment conditions, stayed sealed and started no scene. `sarah-exposed-refusal.log`. |
| Sarah-only cycle | State/prop transitions passed. Removal scene `0x00010000` and replacement `0x00020001` completed; held and stowed props were visible, then hidden. Player stayed sealed and idle. `sarah-unseal-1.log`, `sarah-seal-1.log`, matching captures and full Animation log. |
| Simultaneous removal | Passed. Player scene `0x00030002` and Sarah scene `0x00040003` overlapped and completed independently. Both ended idle/unsealed with separate visible hip props. `overlap-removal.log`, `overlap-scene-completion.log`, `overlapping-removal-settled.png`. |
| Release during overlap | Passed. Sarah scene `0x00060005` was cancelled and the binding cleared while player scene `0x00050004` continued to completion. `release-during-overlap.log`, `release-during-overlap-animation.log`. |
| Save/load during motion | Passed for this fixture. Both were actively unsealing before the named save. Sarah was then explicitly released before loading it. Load restored her binding and ownership `0x28`, separately from player ownership `0x0`. Both returned idle with zero scene handles and no manual override; player reconciled unsealed and Sarah sealed according to their different native preferences. `motion-save.json`, `motion-save-load.log`, `recovered-after-motion-save.png`. |
| Equipment removal during motion | Passed. Unequipping Sarah's `00104632` interrupted her scene and released the session; player stayed idle/unsealed. Her original helmet was re-equipped and confirmed through a fresh bind/dump, then released again. `equipment-interruption.log`, `final-restoration.log`. |
| Final cleanup | Passed for live release. No companion session or saved binding remained; Sarah's hair fade scalar was 1.0 before release. The private game was left open for inspection. |

## Confirmed visual failure

In QASmoke, Sarah changes to her civilian outfit. Her helmet remains in equipped
inventory and the runtime reports phase 2 (sealed), but she is visibly bareheaded
both before removal and after replacement. The scene can create and animate the
held helmet and hip clone; it does not make the native worn helmet appear at the
sealed endpoint. Compare `sarah-safe-baseline.png`, `sarah-unsealed-1.png`,
`sarah-stowed-1.png` and `sarah-sealed-1.png`.

A separate native NPC outfit-visibility rule appears to override the helmet
actor values. That is a working explanation, not a traced engine cause. The next
implementation should account for actual NPC apparel visibility before claiming
or animating a worn helmet. Do not treat the protocol's actor-value-derived
`VisualSealed` as proof of visible NPC geometry.

## User observation

The user reported "No other obvious issue" when asked about Sarah's hand
alignment, hair fade and hip placement during the watched cycles. This feedback
applies to this Sarah/Constellation-helmet fixture; the indoor worn-helmet
visibility failure remains open.

## Remaining limits

This run does not accept exact hand contact, hair-fade timing, all outfit/helmet
combinations, positional audio, death/wait/dismissal behavior, release while
unloaded, or broad save/load coverage. The save was taken during active removal;
it was not proven to land on a particular fade frame. The state checks above do
not override the visible worn-helmet failure. The user's observation above does
not establish exact contact or fade timing, or coverage of other fixtures.
