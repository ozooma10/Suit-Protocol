# Animated state commitment

`Protocol` gives a cue-confirmed animated state a short settle window before an
automatic request may reverse it. `ProtocolConfig::commitmentSeconds` is built
in at 2 s; its former menu slider has been retired. This changes presentation timing,
not vanilla's eventual target state. Each actor owns its own window.

## Runtime contract

- `Commit` records the target and a deadline from the last verified tick when
  the authored transition commit cue arrives.
  Forced completion, failed scenes and instant swaps do not manufacture a commit.
- `CommitmentHolds` applies only to automatic and exposure requests for the
  opposite state. Manual requests bypass it. The 2-second window is built in.
- New environment information, reconciliation and world replacement clear the
  commitment. Confirmed exposure also clears the settle that cancelling a
  committed unseal records, so the exposure seal does not wait it out. No deadline or scene handle is persisted across a load.
- Loading, matching companion stagger and a commitment hold reset the pending
  deferral clock. Time spent deliberately waiting for presentation must not
  cause an instant fallback midway through the hold.

## Withdrawn departure intent

`CancelAnticipatedExposure` removes only pending exposure work and marks an
active exposure seal as withdrawn; it does nothing once exposure is confirmed,
because that seal is no longer a prediction. It lets already-started motion finish. A late
failure must retain that provenance so it cannot retry an abandoned departure;
renewed intent clears the withdrawal. Exposure still takes precedence.

The vanilla observer keeps its remembered decision when anticipation ends.
Calling `Forget` there would fabricate a new decision edge, erase a deliberate
manual override and defeat repeated-policy suppression. Actual travel and
reconciliation retain their separate reset behavior.

## Verification and limits

Core groups cover held reversal/release, manual and critical bypass, new
information, zero, missing commit cues, renewed intent, withdrawn failures,
foreign work and exposure. `Run-DepartureRaces.ps1` records bounded injected
orderings on real callbacks; [ship exit evidence](archive/SHIP_EXIT_CHECKS.md) identifies
the exact older tested binaries. Natural frequency and the feel of the 2 s
window remain live questions. The original design/review is retained in Git at
`7aa1489:docs/PLAN-commitment-layer.md`.
