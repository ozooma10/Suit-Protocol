# Companion lifecycle follow-up — 2026-10-20

The automatic companion keeps its session across long loading pauses and can
re-enroll after support is switched off/on while its actor is unloaded. The
final local build passes eight extended lifecycle groups and all nine earlier
follower regression groups. These results extend the
[automatic enrollment milestone](COMPANION_AUTOMATIC_ACCEPTANCE.md).

## Fixes found by the new checks

- A door load can stop every frame tick. The first returning frame previously
  saw an expired follower report and released/rebound Sarah before Papyrus could
  refresh it, adopting the destination instantly and skipping her animation.
  `ca0172d` gives the existing automatic session a bounded five-second recovery
  window. Repeated unavailable reports cannot extend it; confirmed waiting,
  dismissal or disabled support still withdraw selection immediately.
- If support was disabled while Sarah was unloaded, then re-enabled before
  cleanup, the completed release incorrectly suppressed her new enrollment.
  `d4f3e6f` distinguishes selection/settings cleanup from explicit release and
  external-presentation suppression. Cleanup still finishes before a new bind.

`b31165c` adds cell/fallback diagnostics. `cd8b7ce` makes the companion test helper
request normal window close, retain the process handle, verify exit code zero,
and refuse a forced-termination fallback. `2825d52` retains the new regression
runner. Earlier acceptance documents keep their historical shutdown limits.

## Exact build and session

Native source revision: `d4f3e6f3a72442fc9927adcb497a3648597aef3e`.
MSVC releasedbg build and the complete core suite passed. The core tests include
an expired report after an unobserved loading pause, bounded recovery despite
repeated unavailable reports, and immediate withdrawal on confirmed changes.
Built and installed DLL SHA-256:
`08C1A161B5D0468C4A97706697A448AF23A7E191BEE9761778BC6DF558C70753`.
The production follower/native PEX hashes match the earlier acceptance record;
`final-payload.json` records all four current build/deployment hashes.

Run: `build/companion-acceptance/artifacts/20261021-031202-340-SuitCompanion`.
The directory uses UTC; the local test date is October 20. Starfield 1.16.244.0,
PID `33276`, creation FILETIME `134370259268357342`, native harness session
`AB09B48A-B677-4596-AB5B-00988940C08A`. Both runners used the shared lock, copied
saves, private Settings values confirmed in the live log, and background native
commands/captures without desktop input.

## Passing checks on this DLL

`231313-companion-lifecycle.json` records all eight extended groups:

1. Sarah's 3D unloads in a distant cell while she retains her follower role;
   returning safely restores the unsealed endpoint.
2. Dismissal while unloaded retains ownership until cleanup can run; an Andreja
   replacement binds only after Sarah returns and releases.
3. Disabling support during removal releases ownership; re-enabling enrolls.
4. Switching to Manual during removal releases; Automatic enrolls again.
5. Disabling/re-enabling while unloaded finishes pending cleanup and re-enrolls.
6. Cydonia's actual exit door seals Sarah through an animation without rebinding.
7. Reversing through the exit door during indoor removal ends sealed outside
   and remains sealed after a further six seconds, with no late unseal.
8. Returning indoors after interruption produces the normal stowed endpoint.

After reloading the original copied seed, `follower-regression.json` records
all nine prior groups passing: enrollment, independent breathable arrival,
shared stagger, waiting release, resume/player-environment isolation, automatic
save/load, dismissal, explicit-release suppression, and ordered replacement.
The player/Sarah arrival scene starts were **0.813 seconds** apart.

Both runners verified unchanged original save/sidecar hashes. The owned game
completed normal window close at `03:21:38 UTC`, exit code **0**. All four
registered temporary MO2 directories were removed with no evidence warnings.
Production Settings values were not edited. Results, log slices, native events,
screenshots, source copies and payload manifests remain in the artifact folder.

## Visual evidence and limits

All six extended captures were reviewed. Five show the expected static endpoints:
restored suit/hair/hip helmet, native outfit after disable, sealed outdoor state
before and after interruption, and stowed indoor return. In
`231313-automatic-after-manual-switch.png`, Sarah is out of frame; that particular
step has runtime evidence only.

All seven follower captures and `final-andreja-clear.png` were reviewed. Arrival
and load show Sarah's suit, hair and hip helmet; wait/dismissal restore her normal
outfit. The resume view shows her suit and bare head but obscures the hip prop.
Sarah is out of frame in exposed enrollment; the extended outdoor captures
provide the sealed visual evidence. The original replacement frame is occluded;
the supplemental frame clearly shows Andreja's suit/hip helmet and Sarah's
restored native outfit. These are static endpoint observations.

Actor placement uses native moves, so natural follower pathfinding, ship airlocks,
long sessions, recruitment dialogue, broad equipment coverage and continuous
animation quality remain unqualified. Held dialogue, anticipatory departure and
companion spatial audio remain future features.

## Retained failures

`20261021-025727-254-SuitCompanion` retains an initial invalid unload stimulus
(`Disable` also changed vanilla follower selection) and the subsequent real
door-load ownership failure. The fixture now uses a distant-cell move.
`20261021-030718-827-SuitCompanion` retains the off/on-during-unloaded-cleanup
failure. Both failures informed the fixes above; only the final DLL/run is
accepted by this record.
