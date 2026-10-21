# Ship exit checks

The existing approach path passed background acceptance at the landed Frontier
on 2026-10-21. No ship-specific production change was needed for this hatch:
its actual teleport destination is readable, and the existing clearance and
directed-movement rules apply without aiming.

Run: `build/companion-acceptance/artifacts/20261021-161155-585-SuitCompanion`.
Result: `122206-ship-hatch.json`, five checks passed:

- Standing near the hatch did not arm departure.
- A lateral pass-by stayed unsealed; the endpoint had a clear authored-point ray.
- A directed approach with yaw zero, facing away from the hatch to the south,
  completed sealing inside the ship before activation.
- Actual hatch activation and travel retained the sealed helmet outside.
- Boarding the breathable ship again produced normal animated removal.

The ship was `Frontier_ModularREF` (`0003F7E8`), with interior cell `04100136`,
interior hatch `0427D815`, exterior hatch `0410056F`, and exposed exterior cell
`FF016A54`. These dynamic IDs belong to that run. Anticipation and the sealing
scene began at 12:22:39.794; exterior arrival was at 12:22:49.259. Return to the
ship was at 12:22:54.988, followed by removal at 12:22:57.108.

The runner uses native mailbox commands, scripted trajectories and real door
activation. It records sampled positions and requires sealing before the cell
change. Sarah was disabled to isolate the player and avoid actor obstruction.
This is not natural locomotion, companion ship-travel, or visual-motion acceptance.

Earlier exploratory trajectories encountered cabin collision, which displaced
the player and prevented a continuous directed approach. The first full runner
attempt, `122018-ship-hatch.json`, timed out establishing the unsealed baseline.
That result is retained. The final runner uses the hab corridor and reconciles
the idle presentation before measured intervals; no reconciliation is used to
produce the positive sealing result.

The test used DLL SHA-256
`6DFBAF4504CED9E5DA13F416059B18B0EC0B5FEE07710869F9B0985A19EFD139`, already
deployed at the airlock milestone, with scripts recompiled from the same
production sources. No production payload was changed. The owned game closed
normally with exit code zero, all four owned MO2 directories were cleaned up,
and the original save and cosave hashes remained unchanged.

## Remaining ship interactions

Cockpit **Exit Ship**, getting up from the pilot seat, docking into another ship,
breathable landing sites, open ramps and other hull layouts remain separate
acceptance. The cockpit shortcut is not a load-door approach and has no new
anticipation integration in this build. Existing furniture/loading deferrals
and ordinary destination policy still apply.

Read-only inspection of the installed 1.16.244 executable found a distinct
`TakeoffMenu_ExitShip` event registration and its native travel consumer. This
is an investigation lead, not runtime acceptance or a reason to call the
CommonLib getter, whose current binding is unavailable. Before adding it,
verify the actual destination marker and the event-to-fade timing in a seated
fixture. Do not infer departure from menu closure or standing up, and do not
delay native travel to make room for a helmet animation.
