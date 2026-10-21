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

Implementation slices: `32d7ce3` adds the native handoff; `2f61286` restricts it
to helmet/headwear changes. Capture slices: `c2044be`, `83170b1`.
MSVC releasedbg build and core tests passed. The narrowed adapter was rebuilt,
deployed with Starfield stopped, and exercised in a fresh private session.
Built/installed DLL SHA-256:
`A82681CF802D6714897BB5242141301A2958FF8209E3173946F1D93D0FBBB66C`.

Accepted run: `build/companion-acceptance/artifacts/20261021-013016-916-SuitCompanion`.
All seven companion state/lifecycle groups passed: exposed refusal, Sarah's
cycle, concurrent player motion, independent release, motion save/load/release,
equipment interruption, and native/external hiding. The original save and
sidecar hashes stayed unchanged. The owned game exited normally and its
temporary profile/mods were cleaned up.

The two `sarah-*-motion.json` receipts each contain 16 background frames spanning
about 2.446 seconds. Inspected full images and cropped contact sheets show:

- Removal: seated helmet in frames 1–2, one lifted helmet and uncovered head
  from frame 3, then lowering. Sarah's suit stays visible; no duplicate shell.
- Replacement: one raised helmet, hair fading during seating, then the seated
  helmet and hands withdrawing. No visible duplicate or missing helmet.
- `motion-load-helmet-restored.png` and `force-hide-rebound-helmet.png`: full
  suit, pack and worn helmet after recovery. `final-native-outfit.png`: restored
  civilian clothes and hair after release.
- A repeated post-recovery removal also preserves the suit and shows one helmet.
  The subsequent replacement walks toward the right edge; its clipped frames
  are excluded from full handoff acceptance.

At the handoff the logged native mask changes `7 -> 15 -> 7` (hex). Full outfit
transitions such as `18 -> 7` and `7 -> 18` are explicitly left to vanilla.
`companion-regression.json` records state results and the separate visual review.
This is sampled rear-view acceptance for Sarah's Constellation equipment;
every-frame/all-angle clearance, broader equipment, audio and unloaded release
are not qualified. Automatic follower enrollment is still unimplemented.

Rejected earlier run: `20261021-011026-794-SuitCompanion`, DLL
`8980C71236029DF3F297F21308741E78786CB1CC782698889FDBCA64052B7EA0`.
Its seven state groups passed and removal overlap disappeared, but a later
replacement capture exposed missing suit geometry. Its visual review and final
report are marked failed; it is not the deployed accepted candidate.

The canonical native findings are in OSF RE's
`tools/ghidra/context_repo/modules/gameplay.actor_equipment.json`, note
"Native worn-apparel refresh for companion helmet handoffs".
