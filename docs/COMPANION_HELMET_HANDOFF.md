# Companion worn/held helmet handoff — 2026-10-20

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
  mask. Actor vtable slot `134` (byte offset `9A0`) names this function.
- Actor `+228` -> AIProcess, process `+8` -> MiddleHighProcessData; its `+570`
  holds the applied apparel mask.
- ID `100540`, RVA `18E6770`: applies that mask to worn-object visibility,
  native holsters and the helmet graph state. Its object visitor at `18E6A80`
  updates native culling through each object's own visibility record.
- Native callers including `B71A4B..B71A69`, `18C5D60..18C5DDD` and
  `1A851EC..1A85226` establish the compute, mask-store, apply order.

The wrapper verifies both resolved RVAs and entry bytes, checks the actor's
getter slot and process identity, and refuses transient missing data. A changed
native contract falls back to vanilla's normal refresh. It does not call an
unverified appearance rebuild or manipulate AI.

Static evidence: OSF RE `tools/ghidra/out/20261020-210545-decompile.json`
(visitor), `210618-decompile.json` (compute), `210706-decompile.json` (apply),
and `210713-decompile.json` (caller). Raw output is also retained under this
repository's `build/companion-acceptance/native-apparel-*.txt`.

## Validation

MSVC releasedbg build and core tests passed. Deployment verified matching DLLs:
`8980C71236029DF3F297F21308741E78786CB1CC782698889FDBCA64052B7EA0`.

Private run: `build/companion-acceptance/artifacts/20261021-011026-794-SuitCompanion`.
All seven companion state/lifecycle groups passed, including concurrent player
motion, release, equipment interruption, external hiding and save/load. The
original fixture and sidecar hashes stayed unchanged.

The removal's 16-frame sequence spans the worn-to-held handoff: frames 1–3
show the seated helmet; frames 4–16 show one lifted helmet and Sarah's uncovered
head as hair fades back in. The former duplicate worn shell is absent.
The native mask changes `7 -> 15` (hex) at the cue. Re-sealing returns it to `7`;
release restores `18` and Sarah's civilian outfit.

The first replacement burst began after seating; it proves the seated endpoint,
not the replacement handoff. A targeted earlier capture is still needed.
Frame sampling does not establish every rendered frame or all-angle clearance.
