# Anticipatory sealing

Automatic mode watches a nearby load door under the player's reticle. After a
0.4-second dwell, a read-only Papyrus query checks whether that door is usable.
Native code resolves its actual teleport destination and evaluates the existing
vanilla atmosphere condition and not-sealed location keyword there. A confirmed
exposed exterior starts an anticipated-exposure request for the player and the
automatically managed companion in the same departure cell.

Both actors retain their existing scene, interruption, fitting and deferral
rules. Arrival staggering does not delay sealing. The real equipment and all
gameplay statistics remain unchanged.

## Bounds and cancellation

- The door must be in the player's interior cell, within four metres, have
  teleport data, and be unlocked, enabled and accessible.
- Unknown destinations and interior destinations do not start anticipation.
- Aim loss has a one-second grace period. Look away or leave range and ordinary
  indoor policy resumes. Cancellation withdraws only anticipated-exposure work;
  manual and critical safety requests retain their ownership.
- Destination evidence expires after 2.5 seconds unless refreshed. Queries have
  a two-second deadline; tokens survive resets and cannot cross aim/cell changes.
- Activating the recognized exit retains intent through a fade, for at most
  30 seconds. Repeated activation does not extend that bound. Loading, a new
  world, reconciliation and leaving Automatic mode clear intent.
- Explicit diagnostic companion bindings do not participate. A waiting,
  dismissed, unloaded or different-cell companion keeps its existing lifecycle.

The mod does not block door activation or hold up travel. Quickly activating an
exit can still leave insufficient time for a complete animation; the existing
destination policy then handles the transition. Cockpit menu travel, open ramps,
scripted activators and destinations without readable teleport evidence are
outside this first implementation.

## Native destination evidence

Starfield 1.16.244.0's Papyrus `GetTeleportCell` follows the destination reference's
ordinary parent-cell pointer. The Cydonia pair `002B3BC7` -> `002DC7E0` demonstrates
that the pointer can be null while the destination still has a persistent cell.
The first query-only fixture therefore correctly declined to anticipate.

Read-only inspection of the owned second fixture confirmed the actual teleport
handle resolves to `002DC7E0`, with a null ordinary parent cell and a persistent
cell extra. The adapter now uses that exact destination reference and the native
persistent-cell fallback. It does not scan unrelated destination references or
infer the destination's air from the source planet.

Static evidence from the installed executable: Papyrus getter RVA `2075100`
reads extra type `29`, payload pointer at `+18`; helper `2CDFD0` resolves the
handle at payload `+8`. The persistent-cell helper at `512F00` reads extra type
`0B`, cell pointer `+18`. Raw reads are guarded and cell identity is resolved
before use. Handle resolution uses CommonLib's existing owning pointer API.
The reticle slot at player `+F90` has separate prior 1.16.244 runtime evidence
in OSF RE's `gameplay.crosshair_pick` module and was confirmed against the real
Cydonia exit in these fixtures. The current dependency's commented member offset
does not match its compiled layout, so this adapter uses a guarded read.

The atmosphere form delegates to vanilla `BodyHasKeyword` checks. Its native
planet resolver at RVA `910690` also follows the persistent-cell fallback when
the normal parent cell is null. The live Lodge door pair `0006BB50` -> `0005C480`
is a negative control: it reports `BREATHABLE` with neither actor anticipating.

Diagnostic artifacts retained:

- `build/companion-acceptance/artifacts/20261021-044950-813-SuitCompanion`
- `build/companion-acceptance/artifacts/20261021-045707-362-SuitCompanion`

Both runs closed normally. They are diagnostic evidence, not passing acceptance
runs. The second contains `teleport-native-readback.txt` and the process-identity
checked, read-only inspection script. Original fixture saves/settings were not
modified. Positioning experiments and their inconclusive captures are retained.

## Validation

The native releasedbg build, regenerated Papyrus scripts and all 117 core test
groups pass. Four additional groups cover dwell/exposure confirmation, expired
and stale replies, bounded activation and cancellation ownership. Local DLL
deployment is verified independently of game acceptance.

`test/game/Run-Departure.ps1` exercises real reticle targeting, a locked exit,
both actors sealing before activation, look-away cancellation, cancellation
during sealing, Manual mode, real exposed travel and normal indoor return.
`Run-BreathableDeparture.ps1` separately requires a confirmed breathable result
at the Lodge exit, continued targeting and both actors remaining unsealed.
All eight departure groups pass on the final destination adapter; the broader
companion regression matrix is being rerun. The first-person departure captures
show the targeted exit and travelled cells, not either actor's visible helmet.
