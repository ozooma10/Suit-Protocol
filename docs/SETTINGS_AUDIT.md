# Settings audit

Updated 2026-10-22. The simplified menu is implemented. Suit Protocol is
unreleased; previous development settings and APIs have no migration contract.

## Findings and changes

The old menu exposed 14 controls across five groups, including five interacting
timers. Players had to tune internal scheduling and choose between animation
styles whose names obscured their actual behavior. Several groups held only one
control. The new schema has two groups, nine controls, and shorter explanations.

General contains the six everyday controls:

| Control | Default | Purpose |
| --- | --- | --- |
| Helmet control | Automatic | Follow vanilla or use manual control. |
| Animate companion | On | Include one active human companion in Automatic mode. |
| Show helmet on hip | On | Show the stowed helmet. |
| Put helmet on before airless exits | On | Anticipate confirmed exposed departures. |
| Toggle helmet | Unbound | Override the player's helmet state. |
| Hold helmet briefly | Unbound | Optional photo gesture after removal. |

Advanced contains Automatic animation, Hotkey animation, and Block manual
removal in exposed air. Animation options are Animated and Instant; both default
to Animated. The exposure guard defaults to On. The hold gesture stays animated.
OSF Settings controls group navigation; the schema does not introduce a custom
landing page.

The five timers are internal: animation wait 5 s, post-combat calm 4 s, settle
2 s, breathable dwell 0.6 s, transition cooldown 0.25 s. Their runtime protections
remain active without player-facing sliders or hidden saved overrides.

## Unreleased-format cleanup

- Removed the new settings migration, backup/progress files, startup hook, and
  migration tests. Current mode values are `automatic` and `manual`.
- Removed retired settings lists, startup upgrade warnings, and old animation
  aliases. Menu styles accept only `animated` and `instant`.
- Removed the Quick API enum alias. Script style values are now 0 full,
  1 instant, 2 adaptive; the current runner uses the matching value.
- Removed old profile `stow` aliases and root-level placement parsing. Profiles
  use `stowAttachment` and `handoffAttachment`.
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
including menu grouping, defaults, strict setting parsing, current profile
placement, fitted-model gating, and save ownership. The Papyrus script compiles;
the schema validates against OSF Settings' JSON schema; offline PowerShell
harness checks pass. No deployment or in-game menu check was performed.
