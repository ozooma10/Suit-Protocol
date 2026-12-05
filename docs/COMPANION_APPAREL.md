# Companion apparel refresh

The companion now refreshes vanilla's helmet/headwear presentation immediately
at its handoff cue. The removal cue previously showed
the held prop before the worn helmet disappeared. Actor-value readback alone
did not detect that stale presentation.

`CompanionApparel.cpp` follows the native compute/store/apply sequence, only for
the explicitly bound companion and only when presentation changes. It runs in
the existing verified engine frame drain. The ordinary player path, animation
assets/cues, item equipment and saved ownership format are unchanged. No second
geometry override or renderer ownership is introduced. Unavailable process data
keeps a pending refresh for the next safe tick; retired worlds discard it.

Only mask changes confined to helmet/headwear bits `0x12` are expedited. Full
suit/pack/clothing transitions retain vanilla's normal update path. The first
candidate refreshed those too: its state tests passed, but a later cycle after
load and forced hiding rendered Sarah's head and prop without her suit. Leaving
the broader transitions to vanilla corrected the load/rebind visuals in the
follow-up run. The exact engine outfit-loading dependency is not yet traced.

## Native contract

Starfield 1.16.244.0 and matching Address Library:

- ID `100538`, RVA `18E5650`: computes the actor's native apparel visibility
  mask. CommonLibSF: `Actor::ComputeApparelVisibilityMask`, vtable slot `0x134`.
- `MiddleHighProcessData::apparelVisibilityMask` (`+570`, reached through
  `Actor::currentProcess->middleHigh`) holds the applied apparel mask.
- ID `100540`, RVA `18E6770` (`Actor::ApplyApparelVisibility`): applies that mask to worn-object visibility,
  native holsters and the helmet graph state. Its object visitor at `18E6A80`
  updates native culling through each object's own visibility record.
- Native callers including `B71A4B..B71A69`, `18C5D60..18C5DDD` and
  `1A851EC..1A85226` establish the compute, mask-store, apply order.

The wrapper rechecks process identity before the store and refuses transient
missing process data. It does not call an
unverified appearance rebuild or manipulate AI.

Static evidence: OSF RE `tools/ghidra/out/20261020-210545-decompile.json`
(visitor), `210618-decompile.json` (compute), `210706-decompile.json` (apply),
and `210713-decompile.json` (caller). Raw output is also retained under this
repository's `build/companion-acceptance/native-apparel-*.txt`.

## Evidence and limits

The seven-group Sarah/Constellation handoff run and the rejected full-outfit
candidate are indexed in [companion validation](archive/COMPANION_VALIDATION.md).
Static evidence establishes the guarded compute/store/apply sequence; it does
not qualify all equipment or every rendered frame.

The canonical native findings are in OSF RE's
`tools/ghidra/context_repo/modules/gameplay.actor_equipment.json`, note
"Native worn-apparel refresh for companion helmet handoffs".
