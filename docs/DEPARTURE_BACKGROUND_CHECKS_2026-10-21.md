# Background departure checks, 2026-10-21

**The requested background cases passed.** A real wall blocks an earned
approach, a clear lateral pass-by does not arm intent, and approaching a clear
exit starts sealing with the camera facing away. The exact tested departure
PEX/source were deployed at 06:21 EDT. Native code is unchanged from the earlier
build whose 138 core groups passed.

These are live geometry/policy checks using scripted positions, native mailbox
commands and WGC captures. No desktop input or focus recovery was used. Natural
walking, controller feel and other doorway layouts remain separate acceptance.

## Final live evidence

Run `20261021-101342-914-SuitCompanion`, Starfield 1.16.244.0, used a disposable
save copy and private Automatic settings. Source cell `002B3DA2`, door
`002B3BC7`, destination door `002DC7E0`.

| Case | Observed result | Result file |
|---|---|---|
| Directed approach behind a wall | 5 m to 2 m approach armed intent; LOS false, destination unknown, departure inactive, unsealed, no sealing scene. | `061450-departure-approach.json` |
| Remove that wall | Clearance returned; same approach with yaw 135 degrees, away from door at 315 degrees, started sealing. | `061450-departure-approach.json` |
| Clear approach, camera away | Player reached stable SEALED with sealing scene logged. Sarah also reached stable SEALED in companion-enabled checks. | `061659-departure-approach.json` |
| Clear approach, companion excluded | One player sealing scene, no intervening withdrawal/removal; 60/60 head and hip ray observations stayed clear. | `061831-departure-approach.json` |
| Clear lateral pass-by | About 2.5–2.92 m away, true LOS at both ends. Never armed; no anticipation or player sealing scene; remained unsealed. | `061935-departure-approach.json` |

The solid divider was base `00016103` (`StnIntDividerXlWallMid01`), with installed
ESM bounds approximately local X 0..4 m, Y zero, Z 0..3 m. It was placed across
the approach one metre in front of the door. `061450-wall-obstruction.png`
shows it covering the doorway. Only the newly created reference was disabled
and deleted; no fixture save was written.

Artifacts are under `build/companion-acceptance/artifacts/` in that run directory:
per-attempt scripts/results, native position samples, captures,
`Papyrus-final.log`, `Suit Protocol-final.log`, candidate source/PEX,
`ray-watch.psc`, hashes and shutdown evidence. The game closed normally with
exit code 0; cleanup removed all four temporary MO2 directories. Original save
and cosave hashes still match the seed manifest.

## Ray fix and limitations

Root-to-root `HasDirectLOS` rejected the visibly clear Cydonia door. The ray
now runs from `C_Head` to the door's authored `LookAtNode`. It does not use
reticle targeting or `HasDetectionLOS`; the latter changed with yaw in the
diagnostic fixture. Native movement, token, cell and deadline checks remain.

Read-only inspection of the installed 1.16.244 executable and matching Ghidra
database found wrapper RVA `20753E0`, ray helper `1FA7140`, endpoint selector
`1FA41C0`. Named nodes provide world positions; missing nodes fall back to the
reference origin. The ray accepts a hit on its target. The door mesh contains
`LookAtNode`, also confirmed live. No new raw native calls/hooks were added.

**Companions can obstruct the ray.** Companion-enabled controls temporarily
lost clearance after sealing began, then removed/reapplied the helmet. Sarah
was visible between player and door. Excluding her eliminated the fluctuation:
60/60 head and hip rays were clear and one sealing scene completed. This
supports companion occlusion as the cause; hit-object identity was not
instrumented. The implementation remains conservative and does not ignore
actor collisions. Missing nodes/unusual collision can also cause refusals.
A later turn inside the 0.75 m doorway margin cannot be predicted.

## Earlier attempts retained

- `20261021-092700-117-SuitCompanion`: clear-door root-ray rejection; repeated
  getters in the old movement helper did not sustain an approach.
- `20261021-093600-546-SuitCompanion`: stale snapshots blocked setup. A sandbox
  process inventory falsely suggested an exit; the launcher's context confirmed
  the owned process. No crash was established.
- `20261021-094731-296-SuitCompanion`: root/head/hip-to-root and yaw-dependent
  detection probes. `TranslateTo` did not drive the player.
- `20261021-095716-259-SuitCompanion`: camera-away sealing and pass-by observed.
  The first wall asset/transform did not obstruct the final position, so that
  wall attempt is invalid, not a wall-filter failure. Corrected above.

All owned games closed normally. Console `cgf` supplies zero for omitted
optional arguments, so fixtures normalize zero door IDs. Cached coordinates
and real-time interpolation avoid getters/traces inside the movement loop.
Baseline reconciliation occurs outside measured intervals. Final helper cleanup
uses the same path for older approach runners; those wrappers compiled, but
the older full departure/Lodge suites were not rerun.

## Deployment

Only `Scripts/SuitProtocolDeparture.pex` and matching source were replaced,
with backups, Starfield stopped and the shared runner lock held. Unrelated
installed files and original saves were verified unchanged.

- PEX SHA-256: `11CB50FAA276667D2A8712B8AEC888CB5FB72CECBD9452C0941C6BA0298E406B`.
- Unchanged DLL SHA-256: `C954387D07955060E6DE1B2C6C9ACC5146F2B56DBD703EA4C94809EAEC7CC785`.
- Receipt: `build/local-deployment/20261021-062157-departure-authored-ray/deployment.json`.

Production and fixture scripts compile; PowerShell syntax, settings JSON and
diff checks pass. No commit or push was made.
