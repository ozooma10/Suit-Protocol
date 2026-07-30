# Implementation status

| Feature | Status | Notes |
|---|---|---|
| Transactional state machine | Implemented and unit tested | Includes queued requests and priority preemption |
| Cue-time helmet visibility | Implemented | OSF cue → Papyrus bridge → native game-thread queue |
| Render-only presentation | Implemented | Helmet remains equipped; actor value only |
| Manual toggle | Implemented as Papyrus/console API | UI hotkey registration remains |
| Follow-Game mode | Prototype implemented | Observes presentation changes between transitions |
| Critical unsafe seal | Implemented | Instant fallback while player is unstable |
| Delayed safe unseal | Implemented | Requires an external safe/unsafe signal |
| Load reconciliation | Implemented | Never restores an in-flight serialized transition |
| Actual helmet proxy | Interface/cues only | Mesh extraction is the next feasibility spike |
| Boostpack stow | Interface/cues only | Depends on the proxy spike |
| Airlock anticipation | Not started | Must not intercept arbitrary doors |
| First-person visor/audio | Not started | Feedback cues already exist |
| Flashlight preservation | Snapshot seam only | Needs verified native access |
| OSF UI settings/hotkey | Not started | JSON settings are active |

