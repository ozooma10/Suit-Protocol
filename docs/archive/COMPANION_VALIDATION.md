# Companion validation evidence

Fresh fitting and lifecycle results for the 2026-10-22 cleanup are recorded in
[cleanup validation](CLEANUP_VALIDATION.md), including the interrupted automatic
follow-up and remaining coverage. The table below retains earlier builds' results.
Current behavior is documented in
[companion implementation](../COMPANION_IMPLEMENTATION.md); current validation and
remaining work are in [implementation status](../IMPLEMENTATION_STATUS.md).

All run paths below are beneath `build/companion-acceptance/artifacts/`. Fixture
saves and sidecars were copied; accepted runs checked the originals' hashes.
Native state, static captures and sampled motion have distinct coverage.

| Run | Result and scope | DLL SHA-256 |
|---|---|---|
| `20261020-234809-240-SuitCompanion` | Initial manual prototype: independent scenes, save/load and interruption state passed, but Sarah's worn helmet was invisible indoors. Visual result failed. | `1FE3F1567EAD11D236F89230B37E1D12E7CB36E74168F442106793E9F2177CCF` |
| `20261021-002920-356-SuitCompanion` | Seven state/lifecycle groups; suit-show ownership fixed indoor endpoints, but removal still overlapped worn and held shells. Motion remained unaccepted. | `B1F8CFB46A3B1730B9123C8213CF5DBE3FC797658E49E7012453A04655C497B0` |
| `20261021-013016-916-SuitCompanion` | Seven groups plus sampled handoffs after limiting native refresh to helmet/headwear bits. Full suit/pack restored after load and forced hiding. Sarah/Constellation, sampled rear view only. | `A82681CF802D6714897BB5242141301A2958FF8209E3173946F1D93D0FBBB66C` |
| `20261021-022209-877-SuitCompanion` | Nine automatic-follower groups: enrollment, waiting, dismissal, replacement, ownership and save/load. Vanilla role APIs in a private save; recruitment dialogue not tested. | `BE556FD93DB2B86165F137EC84418F9F5652332976F7B5AEA8203605F1D81A0F` |
| `20261021-031202-340-SuitCompanion` | Eight extended lifecycle and nine follower regressions after bounded roster recovery and off/on cleanup fixes. Static endpoint captures; native actor moves do not qualify natural pathfinding. | `08C1A161B5D0468C4A97706697A448AF23A7E191BEE9761778BC6DF558C70753` |
| `20261021-033708-953-SuitCompanion` | Four held-dialogue, eight lifecycle and nine follower groups. Scripted dialogue activation/exit preserves and resumes the same held pose. No dialogue option selection or broad quest-camera coverage. | `29DCFF03D34F60EE84AABA6F23CD1B1223F03CF9C93C4B8931BA9173A8063DBF` |

Later production regression, cockpit/hatch travel, delayed roster recovery and
save/load evidence are indexed in [ship exit checks](SHIP_EXIT_CHECKS.md).
[Sampled motion](MOTION_VALIDATION.md) records normal-speed paired equip,
removal/stow and companion release on production DLL
`696F3E71644CB3A9D4A3E08D8FEFE2F3B7A34FB44DAD5A592DB6BCDADC8DD11D`.
The approximately 350 ms sampling interval leaves intervening frames unqualified.

## Failure evidence worth retaining

- `20261021-011026-794-SuitCompanion`: full-outfit refresh removed handoff
  overlap but later rendered Sarah without her suit. State tests passed; visual
  review failed. This is why [apparel refresh](../COMPANION_APPAREL.md) only expedites
  mask changes within `0x12` and leaves broader outfit transitions to vanilla.
- `20261021-025727-254-SuitCompanion`: `Disable` was an invalid unload stimulus
  because it changed follower selection. A real door load then exposed stale
  roster recovery; the fixture now uses a distant-cell move.
- `20261021-030718-827-SuitCompanion`: disabling/re-enabling support during
  unloaded cleanup incorrectly suppressed enrollment. Cleanup provenance now
  distinguishes settings/selection changes from explicit release.
- `20261021-002438-381-SuitCompanion` and `20261021-021032-626-SuitCompanion`:
  infrastructure failures included recursive FileInfo serialization and a wrong
  Settings log name. Later complete runs supersede those partial outcomes.

Per-case results, source copies, native logs, captures and review notes stay in
the named artifact directories. Earlier narrative reports are recoverable from
Git at `7aa1489:docs/COMPANION_*ACCEPTANCE.md`; the old handoff narrative is at
`7aa1489:docs/COMPANION_HELMET_HANDOFF.md`.
