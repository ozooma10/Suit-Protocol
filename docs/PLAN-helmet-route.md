# Helmet route work plan

Status: updated 2026-08-04. M3 integration is implemented offline; the route
path and interruption matrix still require in-game validation. Companion to
[IMPLEMENTATION_STATUS.md](IMPLEMENTATION_STATUS.md) and OSF Animation's
[actor-runtime RFC](../../OSF%20Animation/docs/RFC-actor-animation-runtime.md).

Goal: a shippable in-game equip -> hold -> stow helmet cycle (and its reverse),
first on today's scene mechanism (M1), then with the Studio route as single
source of truth (M2), then on the OSF actor route runtime (M3). The transaction
core, classifier, hip clone, and load reconciliation are already authoritative
and do not change in any milestone.

## M1 — ship the demo on today's stack (Suit Protocol repo)

No dependency on the RFC. Everything produced here — clips, cue frames, masks,
carrier and handoff transforms — carries into the route asset unchanged.

### Demo-blocking, in order

1. [ ] **Author the real handling clips** (replaces the UnityAstronaut salute
   placeholders; this is the long pole):
   - helmet-off (head -> hand), with the visibility-cue frame;
   - hold loop (helmet in hand, loopable, plausible over locomotion);
   - stow (hand -> hip), with the `suitprotocol.stow.handoff` cue frame;
   - seal-from-hold (hand -> head) and seal (stow -> head path), reusing
     endpoints so every edge starts/ends on the shared station poses;
   - keep the `upperBody` mask contract — locomotion stays engine-driven.
2. [ ] **Align clip endpoints to station poses** so hold-entry from either
   direction and a second-press countermand land on the same hand pose (no pop
   at Held).
3. [ ] **Tune carrier + handoff transforms** for the default helmet class:
   `R_AnimObject1` transform in `suitprotocol.osf.json`, and
   `handoffAttachment` / `handoffHoldMs` / `handoffSettleMs` via the
   profiles.json hot-reload loop. Exit: no visible jump at the reveal, hold,
   or settle.
4. [ ] **In-game validation of the full manual cycle** on one vanilla helmet,
   both player genders: toggle -> unseal -> hold -> stow -> toggle -> seal;
   second press during each transition (rollback before cue, finish+reverse
   after); `DebugDumpProtocol` clean at each stable state.
5. [ ] **Interruption sweep during transitions**: menus, dialogue, furniture,
   combat start, drawn weapon, another OSF scene, save/load mid-transition.
   Exit: every path resolves to a valid stable state with correct helmet
   visuals and no orphaned props.
6. [ ] **Transform pass across the vanilla helmet set**: classify outliers
   (compact / oversized / integrated / unsupported) in profiles.json; record
   per-form overrides only where the default placement fails.
7. [ ] **Helmet identity + Clone3D coverage check** across vanilla and a few
   popular modded helmets (`DebugDumpHelmet`). ARMA-model loader only if a
   demo-relevant helmet actually returns no visual — otherwise it stays
   backlog.

### Not demo-blocking (after the cycle ships)

- [ ] In-game validation backlog from IMPLEMENTATION_STATUS: environment
  classifier, tactical combat seal, player-intent ship egress, hip-stow
  performance.
- [ ] ARMA biped-model loader + material/mod replication (broad modded-helmet
  coverage).
- [ ] Generic airlock registration for non-ship doors.
- [ ] Flashlight preservation.
- [ ] First-person visor.
- [x] Wwise audio cues through OSF listener-relative scene sound lanes; in-game
  validation remains pending.

## M2 — route as source of truth (RFC Phase 0; OSF Animation + Studio)

Gate: M1 items 1–4 done — the clips and cue frames are stable enough to be
worth compiling.

- [ ] Freeze the `actor-route` draft schema fields Studio must emit (stations,
  ownership kinds, transitions, `eventFrame`/`holdFrames`/`edgeBlends`, units).
- [ ] Studio: compile the existing Head/Held/Stowed Prop Route to today's
  artifacts — the scene set, cue names, and the Suit handoff config — from one
  source.
- [ ] OSF Animation: registry/parser fixtures for the route asset (parse,
  validate, reject uncovered writes) without any runtime behavior change.
- [ ] Suit Protocol: replace the seven `integration.*Scene` settings keys with
  the generated contract; hand-maintained IDs are deleted.
- [ ] Parity test: generated scenes reproduce M1 behavior exactly (same cues,
  same timing) before the old config path is removed.

## M3 — actor overlay route runtime (RFC Phase 1; OSF Animation, then Suit Protocol)

Gate: start when the Held-occupies-the-scene-slot limitation actually bites,
or when the first restraint-style consumer begins — whichever comes first.

- [x] OSF Animation: owner-scoped route instances, zero-animation stations,
  `RequestStation`, typed lifecycle events, reversal, suspension around
  cinematic scenes, route-owned prop leases (RFC Phase 1 scope).
- [x] Suit Protocol: prefer Overlay API v1.0 `BeginRoute`/`RequestStation` in
  the StarfieldRuntime integration layer; the transaction core is untouched and
  the generated scenes remain a feature-detected compatibility fallback.
- [ ] Delete what the runtime absorbs: from-hold edge routing
  (`sealFromHoldScene`), the gendered scene-ID pairs (skeleton-family
  selection), and the other-OSF-scene special case in the availability gate
  (Held suspends as cosmetic and reconciles). This waits until OSF 1.4 scene
  fallback support is intentionally dropped.
- [ ] Re-run the M1 item-4/5 validation matrix on the route path.

## Standing rules while this plan runs

- No eighth scene ID. A new posture or edge is authored as a station/edge in
  Studio and is the forcing function to start M2, not more settings glue.
- Keep overlay-specific state in the StarfieldRuntime integration seam. The
  transaction core consumes neutral route effects and remains independent of
  OSF ABI types.
- Never persist clip time or OSF handles; callbacks stay idempotent;
  reasserting the desired state must always converge (this is also the repair
  path the RFC's handoff contract assumes).
