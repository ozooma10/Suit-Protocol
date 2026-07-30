# Implementation status

| Feature | Status | Notes |
|---|---|---|
| Transactional state machine | Implemented and unit tested | Includes queued requests and priority preemption |
| Cue-time helmet visibility | Implemented | OSF cue → Papyrus bridge → native game-thread queue |
| Render-only presentation | Implemented | Helmet remains equipped; actor value only |
| Manual toggle | Implemented | Papyrus/console API plus the OSF UI "Toggle helmet" hotkey (unbound by default) |
| Follow-Game mode | Prototype implemented | Observes presentation changes between transitions |
| Critical unsafe seal | Implemented | Instant fallback while player is unstable |
| Delayed safe unseal | Implemented | Requires an external safe/unsafe signal |
| Load reconciliation | Implemented | Never restores an in-flight serialized transition |
| Equipped helmet identity | Implemented, needs broad in-game validation | Worn slot 36 plus vanilla helmet keyword |
| Helmet profile parsing | Implemented and unit tested | Per-form classification and hand/stow transforms |
| Actual helmet proxy | `Clone3D` feasibility spike implemented | Exact ownership, hand/stow attachment, cleanup, debug commands; ARMA fallback remains |
| Equipment/3D invalidation | Implemented for owned proxy | Destroys proxy when helmet or player root changes |
| Hip stow | Implemented | Rigid `C_Hips` placement inheriting pelvis animation; per-helmet placement tuning remains available |
| Player-ship ramp anticipation | Implemented, needs in-game validation | Payload-less native ramp event is gated to the current ship observed in space; generic doors remain untouched |
| First-person visor/audio | Not started | Feedback cues already exist |
| Flashlight preservation | Initial unequip handoff, needs in-game validation | Frames 24–36 keep the live worn helmet visible while the hand proxy carrier is co-located for the frame-36 swap; the carrier eases onto its authored path by frame 48. Preservation after the visual hide still needs verified native access |
| OSF UI settings/hotkey | Implemented | OSF UI owns every tunable and live-applies through the command queue; settings.json is load-time-only; degrades silently when OSF UI is absent |
