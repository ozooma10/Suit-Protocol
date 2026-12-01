# Settings audit

Updated 2026-10-22. The simplified menu is implemented. Suit Protocol is
unreleased; previous development settings and APIs have no migration contract.

## Findings and changes

The old menu exposed 14 controls across five groups, including five interacting
timers. Players had to tune internal scheduling and choose between animation
styles whose names obscured their actual behavior. Several groups held only one
control. The new schema has one group, five controls, and shorter explanations.

General contains only the everyday controls:

| Control | Default | Purpose |
| --- | --- | --- |
| Helmet control | Automatic | Follow vanilla or use manual control. |
| Animate companion | On | Include one active human companion in Automatic mode. |
| Show helmet on hip | On | Show the stowed helmet. |
| Toggle helmet | Unbound | Override the player's helmet state. |
| Hold helmet briefly | Unbound | Optional photo gesture after removal. |

There is no Advanced group. Automatic changes and the toggle use adaptive,
normal-speed animation with the existing instant fallback. Departure preparation
is built into Automatic mode, and the exposed-air manual removal guard is always
enabled. The hold gesture stays animated. These behaviors have no settings
parser or saved overrides. OSF Settings controls group navigation; the schema
does not introduce a custom landing page.

The five timers are internal: animation wait 5 s, post-combat calm 4 s, settle
2 s, breathable dwell 0.6 s, transition cooldown 0.25 s. Their runtime protections
remain active without player-facing sliders or hidden saved overrides.

## Unreleased-format cleanup

- Removed the new settings migration, backup/progress files, startup hook, and
  migration tests. Current mode values are `automatic` and `manual`.
- Removed retired settings lists, startup upgrade warnings, and animation-style
  settings and their parser. Script requests still select their own style.
- Removed the Quick API enum alias. Script style values were then 0 full,
  1 instant, 2 adaptive; `RequestState` later replaced reason, priority and
  style with a request kind and an instant flag.
- Removed old profile `stow` aliases and root-level placement parsing. Profiles
  use `stowAttachment`; a later cleanup folded the identical
  `handoffAttachment` into it.
- Removed the unconditional Constellation form-ID fitting exemption. Automatic
  animation requires a verified model pair or an explicit supported profile.
- Removed obsolete companion save readers. Current records are player `HELM`
  v1 and companion `COMP` v3.
- Removed five compatibility-only Papyrus natives and their unused command
  handlers. Recompiled the current script declaration.
- Removed deployment cleanup lists for obsolete development artifacts.

Game/dependency validation, exact model matching, safe runtime fallbacks, and
preservation of edited profiles during deployment remain active. The development
runbook now explicitly requires current formats without development migrations.

## Verification

The production DLL builds with test hooks disabled. All 160 C++ core tests pass,
including menu grouping, defaults, rejection of removed settings, current profile
placement, fitted-model gating, and save ownership. The schema validates against
OSF Settings' JSON schema, and the updated visibility fixture passes PowerShell
syntax validation. The verified build and menu were deployed locally with
backups and matching SHA-256 hashes; the existing tuned profile and unrelated
files were preserved. See [implementation status](IMPLEMENTATION_STATUS.md) for
the receipt.

### In-game checks, 2026-10-22

The installed production Suit Protocol DLL was tested on Starfield 1.16.244.0
in a disposable automatic companion fixture, with instrumented OSF Settings
and private settings values. The actual menu was visually inspected: one General
group, three settings and two hotkeys. Interactive checks verified mode changes,
companion release/resume, hip display off/on, both hotkey editors, binding a hold
key, animated toggle removal/sealing and the completed hold gesture.

Automatic checks passed enrollment, breathable arrival, a measured 2.003 s
player/companion stagger, waiting/resume, player environment isolation, save/load,
dismissal, explicit release and replacement. The source save and sidecars stayed
unchanged. The exposed-air removal guard refused the toggle. With the weapon
drawn, automatic handling waited five seconds before an instant fallback;
animated handling resumed after holstering. Departure preparation was enabled in
diagnostics; a fresh real-door departure run was not performed before the user
requested wrap-up.

Evidence is retained in
[`20261022-205814-682-SuitCompanion`](../build/companion-acceptance/artifacts/20261022-205814-682-SuitCompanion/):

- `165918463-follower-regression.json`: all nine automatic lifecycle groups passed.
- `170350262-simplified-settings.json`: nine menu/control groups passed before a
  drawn-weapon fixture prevented manual sealing.
- `171036392-simplified-hotkeys-and-defaults.json`: animated toggle round trip
  passed before an incorrect hold-state assertion failed.
- `171326147-simplified-hotkeys-and-defaults.json`: corrected hold check, exposure
  guard, default restoration, timeout fallback and animation recovery passed.
- `simplified-menu-open.png`, `result.json` and `controls-restored.json`: menu,
  session completion/cleanup, and exact original keybinding restoration.

Earlier focus, input-duration, fixture and assertion failures remain in the
artifacts. The corrected combined runner was not rerun from start to finish;
the evidence above is scoped component acceptance, not a clean full-suite pass.
Continuous motion, controller feel and audio were not independently qualified.
The user reported that it looked good. The owned game closed normally, all four
temporary MO2 directories were removed, original keybindings were hash-verified,
and MO2 was returned to Default.

Tested Suit Protocol DLL SHA-256:
`9F11A670DE34600A609F59A6DB19F190B5A987EB2B599DED33E79EE067EEAE18`.
Tested schema SHA-256:
`74F1C3382FAECD16992DEB3F539F7B43656604A095DF0397812CAB6DF3154DF6`.
