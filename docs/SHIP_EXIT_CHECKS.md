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

## Cockpit Exit Ship (2026-10-21)

Automatic mode now handles the distinct `TakeoffMenu_ExitShip` event. While
seated in the takeoff menu, the verified frame drain samples the actual landed
exit marker at 5 Hz. The event callback copies scalar evidence only. Evidence
must be at most 0.5 seconds old when the event arrives; queued events expire
after five seconds and cannot cross a world-reset epoch. A landed destination
must be confirmed exposed. Docked/unresolved destinations retain ordinary
policy. Manual mode and disabling departure anticipation disable this handling.

The cockpit path has no reliable animation window. In the observation run
`20261021-164738-410-SuitCompanion`, the next frame already observed the exterior
900.3 ms after the native event. Consequently, accepted cockpit departure uses
an instant seal during the fade. If travel has already changed the cell, fresh
exposure at arrival is also required. If still inside, a bounded cabin hold
prevents removal before travel. Native travel is never delayed. Sitting and
Get Up are not departure events.

Run `20261021-165313-345-SuitCompanion` passed four background checks:

- Pilot-seat idle remains unsealed.
- Native Get Up returns to the cabin without sealing or leaving the cell.
- Native Exit Ship seals instantly during the fade, with no late helmet scene.
- Real hatch boarding restores normal indoor removal.

Exit was dispatched at 12:55:37.399 EDT; the verified frame accepted it and
sealed at 12:55:38.313 (914 ms). The source was `04100136`, ship `0003F7E8`,
and native landing marker `04100680`. Core tests cover stale/missing evidence,
safe/unknown arrival rejection, seated deferral, and retiring in-flight motion.
The observation run's initial ordinary seat activation failed; vanilla
`Actor.MoveToFurniture` established the seated fixture. That failed setup and
the earlier native-script compiler failure are retained in the artifacts.

Final run `20261021-170000-531-SuitCompanion` repeated all four checks after the
lifecycle guard and CommonLib binding update. Exit was dispatched at
13:02:58.821 EDT and sealed at 13:02:59.724 (902.9 ms), while the fade was still
active. The inspected post-fade WGC capture shows the helmet worn outside.
The game closed normally, and all four registered temporary MO2 directories
were removed. Original save/sidecar hashes are unchanged.

The normal build was rebuilt with `suit_test_hooks=false`; the test native's
script name is absent from that DLL. All 147 core groups pass. At 13:03 EDT,
the normal DLL, PDB and setting hint were backed up and hash-verified in the
production MO2 mod with the game stopped and shared runner lock held. No
production Papyrus change was needed. Receipt:
`build/local-deployment/20261021-130350-cockpit-exit/deployment.json`.

- Runtime-tested guarded DLL: `C0751DE1629E3E09A26DEA80794F164C12B7CD729D0C18790186D01138033A58`.
- Deployed normal DLL: `CAB5ACB76E295799E474CEE1E9883102D1779C67A97180326E028AB73F5C0B19`.

The DLL hashes differ intentionally because the private build includes the
event-dispatch test entry point. The normal build uses the same production
sources; its build/deployment evidence is separate from that runtime test.

The CommonLib getter is now verified as AddressLib 93873 (RVA `1678CF0`),
source `6221718`, vtable `4C919C0`, for 1.16.244. Native landed predicate 119909
and marker selector 119957 match the game's own travel worker. Canonical proof
is in OSF RE's `ui.takeoff_menu` context module. Local runtime adapters validate
these bindings and do not use the game's generic fallback destination marker.

This is native-event/background acceptance, not physical button/controller
acceptance. Breathable landing sites, docking, other hulls, long loads, and
companion cockpit departures still need dedicated live checks. Their conservative
guards are implemented; no separate acceptance is claimed here.
