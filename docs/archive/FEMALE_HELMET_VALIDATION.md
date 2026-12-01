# Female helmet alignment, appearance and stowed visibility

2026-10-20 local candidate, Starfield 1.16.244.0, branch `hair-only-fade`.
This follows the [retained variant baseline](HELMET_VARIANT_VALIDATION.md).
Mark I and all other approximate/unverified fits remain excluded.

## Changes

`ResolveEquippedModelFit()` no longer rejects every female actor. It asks the
native ARMA third-person selector which worn model the actor's sex uses, then
requires the existing unique full ground/worn path match. The 19 measured pairs
and 95 generated scene variants are unchanged. A distinct female mesh is not
accepted merely because its male counterpart was measured. The native selector
is gated against the installed executable and matching Address Library.

Matching female actors now receive the same fitted scenes, composed hip/handoff
transforms and native clone material operation as matching male actors. This
restores variant colors without changing armor records, original meshes or
shared materials. Custom scenes and explicit profile classification vetoes
retain their existing behavior.

The missing hip prop had a separate cause. The baseline Cydonia graph reported
`desiredVisible=true` and local scale 1, but world scale remained 0.0001 from
the hidden state. The actor rig adopts attached nodes and subsequently stamps
their world transforms from a separate local buffer. A full scene-node update
alone is overwritten on the next rig update. The final fix synchronizes only
the unique rig entry whose node pointer equals the owned clone, then performs
a guarded zero-time full update of that clone and its descendants/bounds.
It re-resolves the map and validates the index on each change, because equipment
and scene props can rebuild the rig. It does not write body bones or reattach
the prop. `proxyTransformUpdate` measures both operations. Actual bounded memory
access uses a POD-only SEH guard; page-permission queries remain confined to
the one-time executable fingerprint.

Canonical native findings belong to the adjacent OSF RE context modules
`rendering.helmet_clone_materials.json` and `engine.scene_graph_attach.json`.
Existing CommonLib virtual declarations and `NiUpdateData` fields already match
this contract; no dependency header edit is needed.

## Deployment and offline verification

Built with XMake releasedbg and deployed through `suit-protocol-deploy` to
`C:\Modding\Starfield\MO2\mods\Suit Protocol`. The prior complete payload is
backed up under `build/helmet-female/deployment-20261020-165755/before/`.
The existing installed `profiles.json` was preserved.

Tested DLL SHA-256:
`0B292D17DCCDDF46B07D3BBFF161814A396F346B2D462E86E41DF4B29B38E03A`.

DLL and core-test builds passed; the C++ suite passed. The generator check
confirmed all 19 pairs and 95 scenes are current, and all five Python fit/scene
tests passed. The measured maximum geometry residual remains 0.075095 mm.
Tests retain Mark I rejection and reject an unmeasured female mesh path.
The Mark I assertion's mesh-directory spelling was corrected to the actual
`clothes/spacesuit_suitzero` path before commit, and the core suite passed again.
This test-only correction does not change the native-tested runtime or DLL.

## Native harness evidence

Final run: `build/arrival-acceptance/artifacts/20261020-214841-646-SuitProtocolArrival/`.
Session: `AA6507B2-4851-449E-8618-3C0CB2904F86`, owned PID 41976.
The private `Suit Protocol Arrival Testing` profile used the disposable QASmoke
fixture in the mining suit. A test-only Papyrus helper observed native
`ActorBase.GetSex() = 1`; its log and session identity are retained.
Commands used the native SFSE mailbox; images used owned-process background
WGC. No keyboard, mouse, foreground automation or Computer Use was used.

The three builds distinguish geometry/material coverage from the later
visibility correction and its performance optimization:

| Build / artifact run | Completed checks | Result |
| --- | --- | --- |
| `EECE986C…89F1` / `20261020-205757-228` | All 49 female automatic records across 19 fits, every worn/lift/hip/seat sample reviewed | Animated geometry/colors passed; instant Cydonia visibility failed |
| `05A26E58…6F5E` / `20261020-212929-026` | All 19 female manual representatives; all 19 female instant representatives, twice each; 3 male automatic regressions; all captures reviewed | Functional checks passed; update performance rejected |
| `0B292D17…E03A` / `20261020-214841-646` | 5 female manual + 5 female instant cases; 3 male automatic + 3 male instant cases; instant cases repeated twice; all captures reviewed | Passed, zero runtime errors |

The middle build fixed the stale rig-local scale, but repeated `VirtualQuery`
guards averaged 11.5639 ms per update (393 calls; maximum 43.055 ms). The final
build changes only that guard implementation, keeping the same native identity,
unique-node and index checks and the same transform write. It does not change
model selection, materials, measured fits, animations or cues. The full 49-record
sweep is retained evidence for those unchanged paths; it was not rerun in full
on the final binary.

The final female cases were Cydonia, Deimos, UC Security armored, UC Security
and UC Pilot. The male cases were Cydonia, Constellation and Crimson Fleet
Assault. Each animated case applied materials at least three times and completed
both fitted scenes. Instant cases started no scene and verified visible world
scale and the tiny hidden scale on both cycles. Worn, raised, stowed and seating
captures retained the variant finishes with coherent sampled placement. The
stowed props remained visible in both instant captures.

Measured `proxyTransformUpdate` costs on the final binary:

| Interval | Calls | Average | Maximum |
| --- | ---: | ---: | ---: |
| Female setup + instant | 34 | 0.0181 ms | 0.241 ms |
| Female manual | 77 | 0.0069 ms | 0.052 ms |
| Male setup + automatic | 46 | 0.0066 ms | 0.041 ms |
| Male instant | 18 | 0.0127 ms | 0.019 ms |

Counters reset after each dump. These measurements cover this helper in the
fixture, not overall game FPS. `helmet-final-results.json` indexes all 16 final
cases; per-case JSON/logs retain endpoint state, model selection, appearance
calls and captures. The four `review-*-00.jpg` contact sheets contain the reviewed
samples. `source-hashes.json`, `tracked-source.patch`, `new-sources/`, copied
scenario scripts and `deployment-verified.json` preserve the tested inputs.

The owned game exited normally through the native `qqq` command. The harness
then archived the run as passed. `fixture-cleanup.json` records removal of the
exact staged test helper and byte-for-byte restoration of both private INIs and
the private Settings file. The owner receipt was retained as `retired-owner.json`.
No game or MO2 process remained. All 17 deployed payload files were verified;
the installed profile hash remains
`3D250D1361D4DAF3B07410DDEBB2D6B0681E3B2A91BD477295B738CFC35A47FF`.
The final tested DLL remains deployed for normal MO2 use.

## Retained setup failures

The earlier candidate (`EECE986C...89F1`) completed all 49 female animated cases
across 19 fits, with every worn/lift/hip/seat sample reviewed. Variant finishes
were retained and the stowed helmets were visible. However, the separate instant
Cydonia case reproduced the stale tiny world scale. That run is correctly
recorded as failed overall, with `helmet-female-animated-results.json` preserving
the passing animated coverage. Evidence:
`build/arrival-acceptance/artifacts/20261020-205757-228-SuitProtocolArrival/`.
The next candidate adds owned rig-entry synchronization; model selection,
material restoration, measured fits and scenes are unchanged. Its functional
results are retained in `20261020-212929-026-SuitProtocolArrival/rig-sync-results.json`.
That run is recorded as failed overall because of the guard's performance cost.

- The first automatic trial used `forceav`, which left a permanent modifier and
  produced preference 2 when the plugin wrote the base AV. Its result failed
  the boolean stimulus guard. Reloading the pinned save and using `setav`
  corrected the test; subsequent accepted cases require preference exactly 1.
- Early repeated Cydonia trials had invalid framing or an already-equipped hip
  clone, so their state checks are not treated as independent visual acceptance.
  The runner now unequips the requested form first and preserves every repeat
  under a distinct tag.
- A private INI entry alone did not suppress camera vanity orbit. Setting the
  live camera INI value through the native Papyrus API, forcing third person,
  then establishing a single unfrozen free-camera view produced stable captures.
  Only `female-auto-*-accepted` cases count toward the final animated sweep.

The scope is sampled third-person head/hand/hip presentation on one fixture per
sex. It does not prove every body shape, suit, hair style, viewing angle, exact
finger contact, OMOD skin, replacement mesh or gameplay interruption. The common
hand animation still does not adapt individual fingers to every shell shape.
