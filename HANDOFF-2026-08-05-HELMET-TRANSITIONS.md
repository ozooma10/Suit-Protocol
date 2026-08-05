# Helmet transition handoff — 2026-08-05

This document is the resume point for the Suit Protocol Head ↔ Held helmet-transition work.
The implementation is committed and pushed in all three repositories. The only remaining product
gate is a fresh in-game smoke test of the replacement contact-pose approach.

Transfer note: at creation time, this handoff file itself is untracked. Commit/push it or copy it
off the old PC before retiring that machine. The implementation commits listed below are already
on their remotes.

## Current outcome

The unstable runtime arm/head IK experiment has been retired from the helmet route.

Head-to-Held and Held-to-Head now use:

- the `arms` mask for the continuously authored portion of the clip;
- a local-space `contactPose` envelope for only `C_Neck`, `C_Neck1`, and `C_Head`;
- a 12-frame smoothstep approach;
- full authored head/neck contribution from two frames before through two frames after the
  ownership/contact event;
- a 12-frame smoothstep release back to an exact zero contribution.

At partial weight, OSF blends each contact bone from the current engine-evaluated local pose into
the authored clip pose. It does not calculate a world-space target, solve either arm, or mutate a
carrier transform. At full weight, the authored hands, carrier, neck, and head share the same clip
pose. At zero weight, Starfield fully owns the neck/head again.

The configured windows are:

| Transition | Contact frame | Full window | Returns to zero | Clip frames |
| --- | ---: | ---: | ---: | ---: |
| Head → Held | 25 | 23–27 | 39 | 74 |
| Held → Head | 56 | 54–58 | 70 | 74 |

This leaves 35 clean frames after the Head → Held release and four clean frames after the
Held → Head release before graph teardown.

## Why the previous approach was abandoned

The previous `liveReach` implementation tried to read the live head target and solve the authored
right arm/carrier and secondary left arm toward it. Live logs showed very large initial target
errors (roughly 205–282 cm) and discontinuous apply/skip behavior around equipment-driven rig
node-table remaps. The result was severe thrashing rather than a tunable residual error.

Do not try to fix this by changing `maxCorrectionCm`, residual tolerances, tracking modes, or reach
window lengths. The failure was architectural: incompatible runtime spaces plus unstable per-frame
solver eligibility. The replacement intentionally stays in local-pose composition.

Earlier live-reach commits remain in history but are superseded by the current heads:

- OSF Animation `73ea10c feat(routes): add live reach correction` is superseded by `b5265f2`.
- OSF Web Services `ad687fd feat(studio): author a transition's live reach...` is superseded by
  `65d5ff0`.
- Suit Protocol `24370e5 YOLO IK Stuff` is superseded by `086f990`.

Do not check out or cherry-pick those earlier commits when resuming.

## Repository state to restore

All tracked implementation work is present on the listed remote branch.

| Repository | Remote | Branch | Required commit | Remote status |
| --- | --- | --- | --- | --- |
| Suit Protocol | `git@github.com:ozooma10/Suit-Protocol.git` | `master` | `086f99055c347632a90a9c0dbeb8ce6d4f7795f0` | `origin/master` matched |
| OSF Animation | `https://github.com/ozooma10/osf-animation.git` | `main` | `b5265f2137d76f1a727e9a47337b4671132ec8cf` | `origin/main` matched |
| OSF Web Services | `git@github.com:ozooma10/osf-web-services.git` | `main` | `65d5ff0a79c1d992948040787f1a27d35ba48598` | `origin/main` matched |

The old PC also has untracked `.claude/settings.local.json` files in Suit Protocol and OSF
Animation. They are machine-local settings, not implementation work, and do not need to move.

Recommended sibling layout on the new PC:

```text
C:\Modding\Starfield\
├── OSF Animation\
├── OSF Web Services\
└── Suit Protocol\
```

After cloning, confirm each exact head before building:

```powershell
git -C 'C:\Modding\Starfield\Suit Protocol' rev-parse HEAD
git -C 'C:\Modding\Starfield\OSF Animation' rev-parse HEAD
git -C 'C:\Modding\Starfield\OSF Web Services' rev-parse HEAD
git -C 'C:\Modding\Starfield\OSF Animation' submodule update --init --recursive
```

## Important implementation files

### OSF Animation

- `src/Animation/Scene.h`
  - defines `ContactPose` and its exact-zero/smoothstep `WeightAt` envelope;
  - carries contact metadata through scene plan and stage data.
- `src/Animation/Graph.cpp` and `Graph.h`
  - extend the active binding with contact-only bones at ordinary mask weight zero;
  - capture/use the proven live engine base;
  - apply `max(baseMaskWeight, contactBoneWeight * envelopeWeight)`;
  - leave contact bones unwritten when their envelope reaches zero.
- `src/Animation/GraphManager.cpp`
  - propagates the per-stage contact policy into each graph.
- `src/Registry/SceneRegistry.cpp` and `SceneRegistry.h`
  - parse and validate native `contactPose` route metadata;
  - reject simultaneous `reach` and `contactPose` on one transition.
- `src/Overlay/OverlayService.cpp`
  - propagates `contactPose` into route playback;
  - no longer propagates route `reach`, so the old runtime solver is dormant for overlay routes.
- `test/RoutePlanTest.cpp`, `test/SceneRegistryTest.cpp`, and
  `test/fixtures/Data/OSF/fixture_route.osf.json`
  - pin envelope boundary behavior and schema propagation.

### OSF Web Services / Studio

- `sites/studio/src/authoring/PropRoute.ts`
  - adds portable `PropRouteContactPose` validation;
  - upgrades saved v8 routes by deleting `liveReach` and installing `contactPose`;
  - keeps the old type only for migration compatibility.
- `sites/studio/src/authoring/routeExport.ts`
  - upgrades v7/v8 portable exports through the current definition.
- `sites/studio/src/authoring/routes/helmet-route.json`
  - current built-in route definition, version 9.
- `sites/studio/tests/propRoute.test.ts`, `propRouteRepository.test.ts`, and
  `routeExport.test.ts`
  - cover current v9 data and legacy migration.

### Suit Protocol

- `authoring/helmet-route.overlay.osf.json`
  - source of native route `contactPose` blocks at frames 25 and 56.
- `authoring/helmet-route.export.json`
  - Studio route definition/saved route, both version 9.
- `authoring/ROUTE-CONTRACT.md`
  - normative description of the contact-pose behavior.
- `dist/OSF/SuitProtocol/suitprotocol.routes.osf.json`
  - generated runtime document; never edit it directly.

## Build and verification on the new PC

Prerequisites include Git, Node/npm, xmake, Visual Studio C++ build tools, Starfield/SFSE, and the
usual CommonLibSF requirements. OSF Animation's CommonLibSF checkout is a Git submodule.

Set the deployment root for the PowerShell session, adjusting the path if MO2 is elsewhere:

```powershell
$env:XSE_SF_MODS_PATH = 'C:\Modding\Starfield\MO2\mods'
```

Then verify/build in this order:

```powershell
Set-Location 'C:\Modding\Starfield\OSF Web Services\sites\studio'
npm ci
npm run verify

Set-Location 'C:\Modding\Starfield\Suit Protocol'
& .\authoring\regenerate.ps1 -Check

Set-Location 'C:\Modding\Starfield\OSF Animation'
xmake f -m releasedbg
xmake test
xmake

Set-Location 'C:\Modding\Starfield\Suit Protocol'
xmake f -m releasedbg
xmake
```

The last successful verification on the old PC was:

- OSF Animation: all seven native test suites passed.
- Studio: 474 tests passed, one local-only parity test skipped, then typecheck and production build
  passed.
- Suit Protocol: `authoring/regenerate.ps1 -Check` passed; `xmake test` reported no configured
  tests.
- `git diff --check` passed in all three repositories.

The deployed old-PC hashes were:

- OSF Animation releasedbg DLL and MO2 copy:
  `C6537C326027D909DD589A848104C550ACF27507B32079167692BCC260D601E3`
- Suit route dist file and MO2 copy:
  `60D9405789D564647E1F3157379DEDD336B11A276EFF4FD7A84634F259516D6A`

Those hashes prove the old PC's build/install agreement only. A new build may have different bytes;
compare each new build to its own deployed MO2 copy instead of expecting these historical hashes.

## Remaining live smoke test

Starfield was not running after the final deployment, so the new contact-pose behavior has not yet
been visually proven in game.

1. Start Starfield fresh so the newly built OSF Animation DLL and Suit route are loaded.
2. Enter third person and turn the camera/player head clearly off axis, ideally 45–90 degrees.
3. Run Head → Held and watch the approach, contact/hide event, and return to the live head pose.
4. Run Held → Head with the head looking in a different direction and watch the show/destroy event
   plus release.
5. Repeat while stationary and during ordinary locomotion.

Expected behavior:

- arms remain stable and authored throughout;
- neck/head ease toward the authored contact instead of snapping there;
- no limb or carrier thrashing occurs;
- after contact, the head eases back to the current game pose without an end-of-clip snap;
- the OSF Animation log contains one `[Anim] contact pose full` diagnostic per transition;
- the route produces no `[Anim] live reach ...` diagnostics.

Log location:

```text
%USERPROFILE%\Documents\My Games\Starfield\SFSE\Logs\OSF Animation.log
```

If the result is still wrong, preserve the fresh log and record which direction failed, whether it
failed before/at/after the ownership event, and whether it happened during a `rig re-bind`. Diagnose
that evidence before changing envelope timing.

## Guardrails when resuming

- Do not restore `reach` blocks to the Suit route.
- Do not retune the abandoned runtime IK solver as the first response to a visual issue.
- Do not change Head ↔ Held back to `upperBody`; the intentional base mask is `arms`.
- Do not edit the generated Suit runtime JSON directly; edit authoring inputs and regenerate.
- Preserve the live-base cache/rebind protection in OSF Animation.
- Keep build/deploy/hash evidence separate from an actual in-game result.
- The current changes are committed and pushed; begin from the exact repository heads above.

## First resume action

Clone/pull the three exact commits, build and deploy in the order above, restart Starfield, and run
the two-direction off-axis smoke test. The next decision should be based on that fresh visual result
and its matching OSF Animation log.
