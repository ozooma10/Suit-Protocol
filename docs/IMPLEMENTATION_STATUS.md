# Implementation status

Updated 2026-10-16 for the 0.2.0 revival. Scope: a manual cycle on the vanilla
Constellation Space Helmet, plus Automatic mode as the new default (roadmap
step 2, below). This is a local candidate, not a published release or a fresh
in-game acceptance result.

## Automatic mode (roadmap step 2)

Automatic is now the shipped default; Manual stays selectable. Vanilla's
`ActorShouldHideSpacesuitHelmetCosmeticBreathable_AV` flip is the only trigger.
`VanillaPresentationObserver` writes the committed state back and submits the
decision as an automatic request. `Protocol` performs it as motion, defers it,
or yields to the silent instant swap. Combat, drawn weapon, sprinting,
airborne (jump, fall, jetpack), swimming, menu, loading, dialogue, furniture,
scripted scene, another OSF scene, and an unfitted helmet all defer motion.
**Wait for a clean moment** (5 s) bounds the wait. An unfitted helmet, failed
scene, or unavailable animation swaps instantly. Smart's tactical seal, safe-area
unseal, and ship-exit seal were retired. In Automatic, confirmed exposure
submits an ordinary deferrable seal instead of the critical instant one.

A 2026-10-16 15:54 crash in the deployed 14:31 DLL (pre-Automatic) faulted at
`Starfield.exe+197775F`. The fault is in the lock-free cached read of
`ActorValueOwner::GetActorValue` (RVA 0x19776F0). `ProbeEnvironment`
read the hide value while a helmet and weapon equip, dispatched on another
thread, rebuilt that cache. All hide-value reads now use
`StarfieldRuntime::ReadHideActorValue`. It repeats that fast path through
SEH-guarded reads, after verifying vslot 1 is the 1.16.244 function. A fault
keeps the last state and logs once; dirty or uncached values still use the
engine accessor. The race window itself is not reproduced offline.

Offline-verified (native DLL build and all 94 core test groups pass):

- Vanilla hide plays the removal; vanilla show on exposure plays the equip.
  Nothing changes on screen before the commit.
- Each deferral holds motion in both directions; motion starts animated once
  the window is clean. Manual and Instant-style requests are never deferred.
- The timeout falls back to the instant swap in both directions. Vanilla
  reasserting a decision does not restart it. The fallback never unseals
  without a confirmed breathable reading.
- Unfitted helmets, failed scene starts, failed scene ends, and unavailable
  animation all reach vanilla's state silently.
- A manual press countermands running automatic motion and cancels deferred
  motion. The override survives vanilla reasserts and yields to the next new
  decision after `Forget()`.
- Kinematic sprint and airborne classification covers ramp walking, latches,
  warps, cell changes, and stalled frames.
- Schema defaults match C++ (`mode` = `follow_game` / Automatic). Retired keys
  replay as ignored.

Not verified, and needing the in-game checks in
[PLAN-helmet-route.md](PLAN-helmet-route.md#milestone-2-automatic-mode):

- How vanilla writes the actor value: once per area change, or reasserted every
  frame. Check the `[Policy] vanilla decided/reasserted` lines and look for a
  visible fight with the write-back.
- That an identity change, or the exposure backstop, covers a vanilla write
  masked by the write-back (for example, walking straight back out during a
  deferral).
- Sprint (6.5 m/s horizontal) and airborne (2.5 m/s vertical) thresholds.
  `DebugDumpProtocol` prints measured speeds.
- The `boolBits` swimming and scene-extra bits (scripted scene) on the player,
  including false positives at rest.
- Walking-pace removal on the ship ramp and through building doors, and the
  equip on the exposed side, are still visual checks.

The current candidate adds up to 8 cm lift, 1.5 cm forward clearance, and 18 degrees
of rear-rim tilt to both Lin contact motions. Six arm rotation tracks keep both
hands with the shell without stretching. Seated handoff error remains below
0.20 mm / 0.009 degrees; grip error remains below 0.34 mm / 0.059 degrees.
Both AFs pass the native importer, with other packed tracks and durations
unchanged. The hood window is now removal F62-69 and equip F65-71; native handoff
stays F63/F71. The existing native cleanup and optimized proxy code are unchanged.
See `HELMET_CLEARANCE.md` and `build/helmet-clearance/clearance-report.json`.
Rear/side-view presentation and the new swap timing need the user's game test.
All 85 core test groups pass with these timings, including interruption cleanup.
The two AFs and scene JSON were deployed to MO2 at 18:56 UTC on 2026-10-16,
with matching hashes and 20 other mod files unchanged, including the DLL.
The receipt is `build/helmet-clearance/deployment.json`; installed originals
are retained in `build/helmet-clearance/deployed-before/`. Start through MO2
and use the normal helmet toggle. For an already-running session, reload packs
between animations with `cgf "OSF.ReloadPacks"` before testing.

The preceding proxy optimization was confirmed in the 14:41 session: clone
0.317 ms (native 0.315), attach 0.045 ms (native 0.043), and hair updates
0.033 ms average / 0.154 ms maximum. The user accepted the performance but
reported rear-view transit clipping, which prompted the clearance candidate.
The log is retained in `build/proxy-setup/playtest-20261016-1441/`.

Previously, the user accepted the trimmed, reversed Lin removal preview in game.
Its exact AF bytes were promoted into both `head_to_stowed` and `head_to_held`,
with the accepted F62 hair/hood hide, F63 seated proxy/native handoff and commit,
and F66 release. Hold/stow stages and equip scenes are unchanged. This is a
content-only promotion; the native interruption/visibility implementation is
unchanged. Source rollback and integration evidence are in `build/lin-removal/`.
All 84 core test groups pass with the promoted scene timings. The removal AF
and scene JSON were deployed to MO2 on 2026-10-16 at 17:32 UTC with matching
hashes; 21 other mod files, including the native DLL, were verified unchanged.
See `build/lin-removal/deployment.json`; prior installed content is retained in
`build/lin-removal/deployed-before/`. A running game can load this content using
`cgf "OSF.ReloadPacks"` between animations, then use the normal helmet toggle.
The user subsequently accepted the normal-toggle motion before reporting the
rear-view clipping addressed by the current candidate above.

Before promotion, a separate trimmed, reversed Lin removal preview was prepared.
Its 141-frame contact clip preserves original-speed reach/lift, shortens the
chin adjustment, and blends into the existing held endpoint. It uses native
Suit Protocol cues at F62 (hair hide/hood show), F63 (proxy attach/native helmet
hide/commit), and F66 (hair/hood restore), followed by the existing hold/stow.
The command `cgf "SuitProtocolNative.DebugPreviewLinRemoval"` queues the private
`suitprotocol.preview.lin_removal` scene through the normal protocol, requiring
a visibly sealed Constellation helmet. The override belongs to that request;
ordinary removal and equip scenes were unchanged at that stage. Native build, Papyrus compile,
AF import, and all 84 core test groups pass, including preview interruption,
stale-cue, console deferral, world-reset, and request-isolation regressions.
Round-trip error is below 0.053 degrees / 0.29 mm; seated handoff error is below
0.20 mm / 0.009 degrees. Evidence is in `build/lin-removal-preview/`.
The DLL/PDB, native PSC/PEX, private clip, and preview pack were deployed to MO2
on 2026-10-16 at 17:16 UTC with matching hashes; 17 other mod files were verified
unchanged. The remaining Starfield process used the separate Intimacy test mod,
had no Suit Protocol module loaded, and all replaced targets passed exclusive
access checks. The receipt is `build/lin-removal-preview/deployment.json`;
previous installed files are in its `deployed-before/` directory. The user
subsequently accepted its in-game motion and requested the promotion above.

The user accepted the isolated Lin MQ101 equip preview. The normal equip scenes
now use that fitted clip with a 12-frame / 0.4-second initial pose for the engine's
pickup/held crossfade, followed by the complete original-speed lift and adjustment.
The result is 165 frames / 5.467 seconds. Both equip paths use hair/hood F68-71,
native helmet reveal/commit/seal sound F71, and prop destruction F73. Removal,
pickup, stow, held dwell, and the native interruption/visibility implementation
are unchanged. The normal scenes retain upperBody masks, the equipped-helmet
source, and free movement/camera; they do not run the preview launcher.

The native importer accepts the integrated AF. Round-trip motion error is below
0.000004 degrees with no measured translation change; seated contact error is
below 0.22 mm / 0.006 degrees. Core tests pass, including both retimed equip paths
and the existing interruption/hood ownership tests. Cue replay now uses actual
AF frame counts instead of stopping at frame 99, and validates cue/action/sound
marks against clip length. Evidence is under `build/lin-equip/`; source rollback
copies are in its `before/` directory. Normal-toggle pickup blending and swap
concealment still need the next user playtest.

The equip AF and scene JSON were deployed to MO2 on 2026-10-16 with matching
SHA-256 hashes. All 19 other files in the mod were verified unchanged, including
the DLL, removal clip, profiles, settings, and isolated preview. Deployment
evidence is `build/lin-equip/deployment.json`; the two previous installed files
are in `build/lin-equip/deployed-before/`. An already-running game can load the
new content using `cgf "OSF.ReloadPacks"` between animations, then closing the
console. The next normal Suit Protocol toggle uses the integrated sequence.

The user accepted the integrated motion but saw a one-to-two-frame hair flash
when the real helmet appeared. The 12:33 playtest recorded seven successful equip
windows with release immediately before show_head; hair/hood updates remained
fast (0.034 ms cumulative average / 0.172 ms maximum). The code explicitly restored
the old visible hair before requesting the native helmet reveal, matching that
reported gap. The new candidate reverses the F71 cue order and transfers current
hair/hood visibility to the native helmet without restoring obsolete saved bits.
Non-current targets and interruptions retain restore/retry cleanup. The new
handoff regression and all other core tests pass (83 groups), and the native DLL
build passes. Animation bytes and all cue frame numbers are unchanged. Evidence
and pre-change sources/logs are under `build/lin-hair-handoff/`; visual acceptance
of the handoff fix is pending.

The handoff DLL/PDB and scene JSON were deployed to MO2 after Starfield closed
on 2026-10-16 at 16:50 UTC, with matching SHA-256 hashes. All 18 other mod files
were verified unchanged. The deployment receipt is
`build/lin-hair-handoff/deployment.json`, with previous installed files in
`build/lin-hair-handoff/deployed-before/`. Restart Starfield through MO2 to test
the normal helmet toggle with this DLL.

A subsequent frame-pair report exposed an offset at the worn-to-proxy swap.
The two head-contact AFs now register the Constellation ground-model shell to its
worn `C_Head` skin binding instead of the earlier neck reference. Encoded contact
error is below 0.21 mm / 0.03 degrees; unrelated packed bone tracks are unchanged,
and both files pass the native Animation importer. See
[contact alignment](HELMET_CONTACT_ALIGNMENT.md) for reproduction and hashes.
Core tests pass, and the two corrected AFs are deployed to MO2 with matching hashes.
The user confirmed improved positioning in the follow-up playtest, which exposed
hair appearing inside the proxy when the worn helmet hides.

Initial independent hair timing suppressed at removal F24 and released
at F45; equipping suppressed at F40 and released before native reveal at F56.
The hood-contact timing update below supersedes those original marks. Scalp
visibility is temporary and owned per geometry; interruption, completion,
rollback, reconciliation, and loading clear it. The native DLL compiles and core
tests pass, including all four contact routes, every interruption reason,
stale/synchronous cues, failures, countermand, safety sealing, and load reset.
Actual hair suppression, clearance timing, and cleanup across real loads remain
an in-game acceptance gate. This logic has no Constellation form restriction;
unusual custom hair geometry may need additional matching.

The hair candidate DLL/PDB and scene JSON were deployed to MO2 after Starfield
closed on 2026-10-15. All three deployed hashes match the build/source; existing
settings, profile, and corrected AFs were preserved. Initial hair DLL SHA-256:
`2BBD4C1BF4589F348703F4C0E41108AE4AD55A2A6CC1C3EE06C1B67549E60389`.
Scene SHA-256:
`5B0A8F1BD2E715BF27BA39E826C06C661D16C84C68A30173C4F24341DB7533BE`.
This first hair build was superseded by the performance fix below. Its previous
DLL/PDB/scene copies are in
`build/hair-visibility/deployed-original/20261015-235904`; the deployment record
is `build/hair-visibility/deployment.json`. All 77 core test groups passed.

The 2026-10-16 playtest exposed a severe hair-maintenance performance regression:
160-804 ms ticks while suppressed, stopping at the manual countermand release
and returning at the next hide cue. Both hair.hide cues and countermand release
were logged; normal timed releases were not reached in that session. The hot
snapshot loop repeatedly used VirtualQuery-based diagnostic readers. It now
uses bounded, SEH-protected reads with image/RTTI validation, and caches scalp
matches until the facegen object list changes. Explicit hair timing zones and
restored-bit counts were added. Baseline logs are preserved in
`build/hair-visibility/perf-regression-20261016`; fresh live performance and full
timed release validation are still required.

The optimized DLL/PDB were deployed on 2026-10-16 after a successful native build
and all 78 core test groups. Deployed hashes match; scene cues, settings, and
profiles were preserved. Optimized raw-bit DLL SHA-256:
`9C314D154E4AE446EAB9D2F13B4E9D3B2A7D2DD0A39F04E7B45DFAFAD69BC4BD`.
The prior build is backed up in
`build/hair-visibility/deployed-original/20261016-001025`; verification is in
`build/hair-visibility/performance-deployment.json`.

The 00:10:54-00:12:43 playtest on 2026-10-16 confirmed the performance fix:
hair updates reached 0.022 ms average / 0.048 ms maximum, and all four suppression
windows logged their timed release and restored one owned bit. The cancellation
in that session occurred after release, so active-window interruption and real
load cleanup remain untested. The user's follow-up screenshot still showed hair
inside the proxy: raw-bit readbacks did not prove rendered suppression.

Static inspection of the installed 1.16.244 executable identified the missing
renderer update. The native NiAVObject visibility setter (ID 147242 -> 147241)
propagates through geometry vslot 0x1E0 and marks the graph dirty; direct bit
stores omit both. Hair hide, release, interruption, and replaced-object cleanup
now use the guarded native setter. Cue frames and the optimized scan are unchanged.
The native build and all 78 core test groups pass. The DLL/PDB were deployed to
MO2 at 00:39 on 2026-10-16 after confirming Starfield had closed. Both installed
hashes match the tested build; cues, corrected AFs, settings, and profiles are
unchanged. Native hair-only DLL SHA-256:
`92D0A421E45DA443FED79B26FD9514FDE0FBA03AE1E16269EBF04EAA7A80443F`.
The previous DLL/PDB are backed up in
`build/hair-visibility/deployed-original/20261016-003924`; verification is in
`build/hair-visibility/native-visibility-deployment.json`.
See `DEVELOPMENT.md` for the verified native call contract.

The 00:40:40 session then logged five native hair hide/restore windows, with
0.023 ms cumulative average / 0.062 ms maximum update cost. The user confirmed
hair no longer rendered but reported the bare scalp looked wrong. The requested
hood implementation now reveals the current helmet's own fitted flightcap/hood
geometry during the same hair-hidden window, restoring its native visibility
before hair returns or the worn helmet takes over. The Constellation helmet's
separate male/female flightcap addon and mesh names were verified in the installed
ESM/NIFs. Other helmets need a recognized separate hood model and a loaded matching
geometry; missing candidates are logged and retain the previous hair timing.

The first hood candidate built and all 81 core test groups passed, including temporary
visibility ownership in both directions, replacement, reused/retired load state,
and retry after a failed native restore. Existing cue and interruption tests
continued to pass. The DLL/PDB were deployed to MO2 with matching hashes at 00:59
on 2026-10-16, with Starfield closed. That candidate's DLL SHA-256:
`19773556E18D2FEB9EF0193A5ABE208F4ADD6A7E965CBF6264F5A8D3CE92A15F`.
The prior DLL/PDB are in `build/hood-visibility/deployed-original/20261016-005929`;
the verification manifest is `build/hood-visibility/deployment.json`. Scene cues,
corrected AFs, settings, and profiles were preserved.

The user saw a bare scalp with that candidate. Its 01:07/01:08 logs selected the
correct addon but matched no geometry; hair restores completed and update cost
was 0.038-0.040 ms average, 0.399 ms maximum. A fresh 08:27 session (PID 19800)
identified two causes: the loaded hood name is
`SpaceSuit_FlightCap_01_F_faceBones:0`, and helmet hiding culls its separate
`ExportScene` parent while leaving the leaf bit clear. Before/after snapshots
confirmed the same attached mesh and that the parent contains only the hood.

The corrected candidate accepts that specific name variant and reveals only
exclusive hood containers, rechecking child membership each active tick. Their
original cull states use the existing release/interruption/load cleanup. The
plugin builds and all 82 core test groups pass, including parent-only culling,
shared-container exclusion, and cleanup when a parent becomes shared. DLL/PDB
were deployed with verified hashes at 08:43 on 2026-10-16, with Starfield closed.
Current DLL SHA-256:
`33CD8B38E6440006448256110FBB60D1D9692DCEAA3B1833C2E00AC6BA9504A7`.
Evidence and deployment manifest are in
`build/hood-visibility/mesh-match-20261016-19800/`; the previous build is backed up
in `build/hood-visibility/deployed-original/20261016-084359`. Scene cues, corrected
AFs, settings, and profiles were verified unchanged.

The 09:16-09:19 playtest then matched/revealed the hood in all seven windows and
restored both hood and hair 1/1 in all seven. Combined hair/hood updates measured
0.026 ms average and 0.157 ms maximum over 387 calls. All four cancellations
followed timed release, so active-window interruption remains unproven live.
Evidence is in `build/hood-visibility/validation-20261016-091649/`. The user
reported that the hood appeared to work, but the hood-to-hair swap was obvious
after the helmet cleared the head.

The new timing candidate releases hair on removal at F29 (was F45), and hides
hair on equipping at F51 (was F40), in both variants of each contact clip. Removal
still arms at F24; equipping still releases before native reveal at F56. The
corrected Constellation carrier is about 4.7/4.9 cm from its seated position at
the new swap marks, instead of 30.8/21.2 cm at the old marks. Each override window
is now five frames, intended to conceal the swap under the moving shell.
Interruption/load cleanup and the runtime DLL are unchanged. All 82 core test
groups pass, including shipped-scene replay and all cleanup paths. Exactly four
JSON frame values changed; the scene was deployed to MO2 with Starfield closed
at 10:22 on 2026-10-16. Scene SHA-256:
`024D779DD5A7CB8DB463FA1BBB83760F1E676D0E8800A9F0165575614D96A558`.
The deployment manifest and previous scene backup are under
`build/hood-timing/20261016/`. DLL/PDB, corrected AFs, settings, and profiles were
verified unchanged. Actual concealment, hair clipping, camera angles, and
active-window interruption still need user acceptance.

The first user playtest reports that the cycle mostly works, with pose snaps both
between stages and when reversing during the held pause. The follow-up fix is in
the sibling OSF Animation runtime, rather than the Suit Protocol cue timing:

- Stage replacements capture the displayed, weighted pose. A narrower mask fades
  outgoing bones back to the engine pose, and compose-time rebinding holds the
  outgoing snapshot until an evaluated engine base is available.
- A stopped scene's remaining fade no longer blocks immediate scene playback as
  though it were active standalone playback. Active playback ownership checks remain.
- Native Animation compilation and all twelve engine-free suites pass, including
  new handoff, feathered-mask, dropped-bone, interrupted-blend, and restart cases.

The updated Animation build was deployed to the MO2 `OSF Animation` mod on
2026-10-15 after Starfield closed. Native compilation and all twelve suites were
rerun against the current checkout before installation. The deployed DLL matches
the build SHA-256:
`ED40E616A0F18D4CD23831BD9ED3CB20B5ABA065F9647857371A760F3F1858E0`.
Fresh visual acceptance must cover an uninterrupted cycle in both directions and
a second toggle during the held pause. These runtime fixes do not require new
Suit Protocol scene assets or a change to its pinned public SDK headers.

Initial revival deployment on 2026-10-15 to
`C:\Modding\Starfield\MO2\mods\Suit Protocol` as 0.2.0 used DLL SHA-256:
`A1978D59B3F97F88CC1133597DCEF11DB15D38EBC0F02436EF1998A4F90D0953`.
Retired payloads were removed. The existing profile's stow placement was retained
and missing handoff fields added; the original is backed up at
`build/deployment-backups/20261015-190056/profiles.json`.

| Area | Current implementation | Evidence / remaining gate |
|---|---|---|
| Animation | Scene 1.3; Engine 3.0 frame posts and world-reset invalidation | Native compilation against pinned 1.5.0 headers |
| Settings/input | Native Settings 1.1.2 client, schema, two unbound hotkeys | Schema/default/application tests; menu/hotkeys need live check |
| Removed stack | Overlay, Studio preview, OSF UI bridge, route generator/sidecars | Removed from source and deployment contract |
| Manual cycle | Head -> Held -> Hip and reverse; three-second dwell | Shipped scene cue replay; geometry needs live check |
| Countermand | Rollback before commit, reverse after; direct hand -> head only during dwell | Core tests include exit-to-hip reversal |
| Failures | Failed animated unseal retains head helmet; safe sealing fallback | Core regressions pass |
| Load replacement | Invalidate epoch/handles; adopt loaded world's state | Core reset/stale-event coverage; real load/quit unverified |
| Head contact | Lin equip with 12-frame pickup blend lead-in; upperBody clips, rightArm elsewhere; seal prop cleanup F73 | Isolated Lin motion accepted; normal-toggle blend and both rigs need visuals |
| Scalp hair/hood | Removal F24-29, equip F68-71; fitted hood and exclusive parent reveal; native ownership/cleanup | Hood shows and timed restores verified live at low cost; Lin swap concealment, active interruptions, and loads need playtest |
| Hip prop | Owned Clone3D, exact detach, cached attachment, profile handoff/settle | Retained implementation; Constellation geometry needs live check |
| Automatic/exposure | Default. Vanilla AV flip triggers motion; deferral list, 5 s timeout, instant fallback. Classifier gates unseals; Manual keeps the instant exposure seal | 94 core groups; arrival/exit beats, AV write cadence, motion thresholds, and body bits need live check |
| Audio | Existing listener-relative seal/unseal WAVs | Live audio unverified |
| Broader helmets | Per-form profiles supported | ARMA fallback, material instances, and other fits deferred |

Offline visibility/ownership tests do not prove actual prop creation, skinning,
pivots, flashlight behavior, or camera presentation. Papyrus signatures and
binaries are unchanged. The transition fix has not yet had an in-game visual retest.
