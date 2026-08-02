# Implementation status

| Feature | Status | Notes |
|---|---|---|
| Transactional state machine | Implemented and unit tested | Includes queued requests, priority preservation/preemption, and start-time callback replay |
| Cue-time helmet visibility | Implemented | OSF invokes a synchronous native callback at the authored cue; lifecycle callbacks emitted inside scene startup are buffered until handle binding |
| Render-only presentation | Implemented | Helmet remains equipped; actor value only |
| Manual toggle, countermand, and override | Implemented and unit tested | A second press rolls back before commit or finalizes and reverses after commit; conflicting ambient policy is ignored until exposure, ship-exit intent, loading, or reconciliation clears the override |
| Smart mode | Prototype implemented | Observes presentation changes, anticipates ship egress, seals tactically for combat, and automatically unseals after confirmed safety |
| Automatic environment classifier | Implemented and unit tested; needs in-game validation | Explicit report > vanilla no-oxygen keyword > exterior atmosphere condition > vanilla breathable policy > unknown; generation stamps reject stale reports across identity/load boundaries |
| Critical exposed seal | Implemented | Automatic or explicit exposed state takes the instant fallback even while player activity blocks animation |
| Responsive breathable unseal | Implemented and unit tested | Requires classified breathable for 0.6 seconds; unknown never satisfies automatic unsealing, and only exposed blocks the manual toggle |
| Normal-speed transition policy | Implemented and unit tested | Every animated manual, automatic, and predictive change uses authored 1.0x playback; legacy quick requests normalize to full; critical and in-combat seals can still resolve instantly |
| Tactical combat seal | Implemented and unit tested; needs in-game validation | Smart mode seals on the combat edge in breathable areas unless a manual-unsealed override is active, then holds four seconds after combat before safe unsealing |
| Load reconciliation | Implemented | Resets environment knowledge and overrides; never restores an in-flight serialized transition |
| Player availability gate | Implemented, needs broad in-game validation | Blocks or transactionally interrupts for menus, dialogue, furniture, death, combat, weapon equip/draw/aim, loading, and other OSF scenes; helmet equipment changes stop and reconcile |
| Protocol diagnostics | Implemented | `DebugDumpProtocol` logs transaction state, environment source, raw cell/location/worldspace/ship probe, atmosphere/no-oxygen evidence, override, requests, blocker, and decision settings |
| Performance profiling | Implemented and unit tested | Always-on per-zone frame timing of the game-thread tick; >=4 ms frames log an immediate attributed breakdown; proxy target lookup and topology mutation are separate zones; `DebugDumpPerf` dumps and resets the cumulative summary |
| Equipped helmet identity | Implemented, needs broad in-game validation | Worn slot 36 plus vanilla helmet keyword |
| Transient helmet hold | Implemented and unit tested; needs in-game validation | Every manual and automatic unseal passes through Held, plays the dedicated 90-frame/30-FPS `helmet_hold.af` once, and stows; sealing passes through Held without dwelling; the finite hotkey gesture can be cancelled, and Held interruptions resolve immediately to Head or Stowed according to tactical/safety policy |
| Helmet profile parsing | Implemented and unit tested | Per-form classification, final stow, exact handoff attachment, overlap hold, and settle duration |
| Proxy-to-stow handoff | Implemented and native-build verified; needs in-game validation | `suitprotocol.stow.handoff` reveals the persistent clone at the authored match, holds through OSF-prop destruction, then smoothsteps to the per-helmet final stow; older profiles fall back immediately |
| Actual helmet proxy | `Clone3D` persistent-stow path implemented | Exact clone ownership, stow attachment, cleanup, and debug commands; OSF owns animated hand props; ARMA fallback remains |
| Equipment/3D invalidation | Implemented for owned proxy | Helmet changes destroy the clone; player-root regeneration detaches and rebinds the same owned clone |
| Hip stow | Implemented, needs in-game performance validation | Rigid `C_Hips` placement inheriting pelvis animation; clone, target lookup, and first attachment are staged across ticks, then visibility is an idempotent cached transform write; automatic transform dumps were removed from the hot path |
| Player-intent ship egress | Implemented and native-build verified; needs in-game validation | Cockpit Exit Ship and player activation of a door owned by the current ship start a normal-speed seal; a load-persistent ship boundary handles direct exits and breathable re-entry; landing-ramp state and generic doors remain untouched |
| First-person visor/audio | Audio integrated offline; visor not started | Generated route sound lanes play listener-relative seal/unseal WAVs through OSF's engine-mixed Wwise external-source path; in-game validation pending |
| Flashlight preservation | Not implemented | The visual handoff keeps the worn helmet visible through the authored swap, but preserving lamp intent after the hide still needs verified native state access |
| OSF UI settings/hotkeys | Implemented | OSF UI owns every tunable and live-applies through the command queue; helmet and held-state toggles are unbound by default; settings.json is load-time-only; degrades silently when OSF UI is absent |
