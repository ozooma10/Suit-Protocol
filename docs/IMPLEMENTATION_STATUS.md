# Implementation status

| Feature | Status | Notes |
|---|---|---|
| Transactional state machine | Implemented and unit tested | Includes queued requests, priority preservation/preemption, and start-time callback replay |
| Cue-time helmet visibility | Implemented | OSF invokes a synchronous native callback at the authored cue; lifecycle callbacks emitted inside scene startup are buffered until handle binding |
| Render-only presentation | Implemented | Helmet remains equipped; actor value only |
| Manual toggle and override | Implemented and unit tested | Conflicting ambient policy is ignored until exposure, ramp anticipation, loading, or reconciliation clears the override |
| Follow-Game mode | Prototype implemented | Observes presentation changes and applies safe dwell before unsealing |
| Automatic environment classifier | Implemented and unit tested; needs in-game validation | Explicit report > vanilla no-oxygen keyword > exterior atmosphere condition > vanilla breathable policy > unknown; generation stamps reject stale reports across identity/load boundaries |
| Critical exposed seal | Implemented | Automatic or explicit exposed state takes the instant fallback even while player activity blocks animation |
| Delayed breathable unseal | Implemented and unit tested | Requires classified breathable; unknown never satisfies automatic unsealing, and only exposed blocks the manual toggle |
| Load reconciliation | Implemented | Resets environment knowledge and overrides; never restores an in-flight serialized transition |
| Player availability gate | Implemented, needs broad in-game validation | Blocks or transactionally interrupts for menus, dialogue, furniture, death, combat, drawn/aimed weapons, loading, and other OSF scenes |
| Protocol diagnostics | Implemented | `DebugDumpProtocol` logs transaction state, environment source, raw cell/location/worldspace/ship probe, atmosphere/no-oxygen evidence, override, requests, blocker, and decision settings |
| Performance profiling | Implemented and unit tested | Always-on per-zone frame timing of the game-thread tick; >=4 ms frames log an immediate attributed breakdown; proxy target lookup and topology mutation are separate zones; `DebugDumpPerf` dumps and resets the cumulative summary |
| Equipped helmet identity | Implemented, needs broad in-game validation | Worn slot 36 plus vanilla helmet keyword |
| Helmet profile parsing | Implemented and unit tested | Per-form classification and hand/stow transforms |
| Actual helmet proxy | `Clone3D` feasibility spike implemented | Exact ownership, hand/stow attachment, cleanup, debug commands; ARMA fallback remains |
| Equipment/3D invalidation | Implemented for owned proxy | Destroys proxy when helmet or player root changes |
| Hip stow | Implemented, needs in-game performance validation | Rigid `C_Hips` placement inheriting pelvis animation; clone, target lookup, and first attachment are staged across ticks, then visibility is an idempotent cached transform write; automatic transform dumps were removed from the hot path |
| Player-ship ramp anticipation | Implemented, needs in-game validation | Payload-less native ramp event is gated to the current ship observed in space; generic doors remain untouched |
| First-person visor/audio | Not started | Feedback cues already exist |
| Flashlight preservation | Initial unequip handoff, needs in-game validation | Frames 24–36 keep the live worn helmet visible while the hand proxy carrier is co-located for the frame-36 swap; the carrier eases onto its authored path by frame 48. Preservation after the visual hide still needs verified native access |
| OSF UI settings/hotkey | Implemented | OSF UI owns every tunable and live-applies through the command queue; settings.json is load-time-only; degrades silently when OSF UI is absent |
