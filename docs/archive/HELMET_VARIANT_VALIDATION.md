# Remaining helmet variants and female fixture

This is the retained pre-fix baseline. See [female helmet validation](FEMALE_HELMET_VALIDATION.md)
for the subsequent female selection, color and stowed-visibility fixes.

Local native-harness testing on 2026-10-20, using the installed `d442c4f`
implementation. The production DLL, scenes, fits and profiles were not changed.
Mark I and the other unverified approximate pairs remain excluded.

## Scope and result

The remaining **30 male armor records passed** the fitted removal, hold, stow
and equip cycle checks. Together with the previous 19 representative records,
this covers all **49 armor records** associated with the 19 verified model
pairs, including 15 records named `NOTPLAYABLE`. Each additional record selected
its expected fit, applied material restoration to the hip and both scene props,
and reached idle unsealed/sealed endpoints without runtime errors. Sampled
captures retain the variants' appearance and show coherent placement.

The female fixture was created from the disposable pinned save with the native
`player.sexchange` command. A test-only Papyrus helper observed
`ActorBase.GetSex()` changing from 0 to 1, and the log/session identity were
preserved. This is one female body in the mining suit, not all body shapes.

All 49 female records completed automatic policy checks: **48 selected
`NO_FITTED_PROFILE` and instant fallback**, while the playable Constellation
form used its existing legacy animation. None selected a model correction or
received the new material-restoration operation. These are policy observations,
not female alignment acceptance.

All **19 representative female manual cycles** also reached idle endpoints.
Each played the two legacy removal/equip scenes, with no fitted scene and zero
material-restoration calls. This confirms the existing fallback path, not
correct female contact or appearance.

## Female presentation findings

Female alignment is **not accepted**. `ResolveEquippedModelFit()` explicitly
rejects female actors. Material restoration is also conditional on this match,
so the female props retain the older behavior even when a manual scene plays.

- Cydonia's manual held and hip props lose the worn helmet's yellow details.
- Deimos loses its red treatment on the hip.
- UC SEC, Xeno Specialist, SysDef, Vanguard and SY-920 variants show default
  prop colors instead of their equipped variants in sampled automatic captures.
  Both UC SEC representative manual cycles also lose their equipped colors.
- Cydonia's automatic fallback hides the worn helmet, but its hip prop is not
  visible in the sampled rear view. A repeat with the preference verified at 1
  and an extra three-second capture delay reproduces this. Its manual cycle does
  show the hip prop. The cause has not been established by this test.
  A further repeat reports `proxy=present location=stow desiredVisible=true`
  while the rendered hip remains absent; this narrows the observation without
  proving why it happens.

Other automatic captures also omit some hip props, including Mantis, Diver and
Crimson Fleet Officer. Their manual captures show hip props. Do not infer successful
rendering from `visual=UNSEALED`: that diagnostic reports actor-value-derived
presentation state, not a rendered-pixel or scene-graph visibility assertion.
Female automatic fallback and manual presentation need implementation work and
fresh acceptance before being described as supported.

## Evidence and reproduction

The earlier representative run is
`build/arrival-acceptance/artifacts/20261020-194239-263-SuitProtocolArrival/`.
The first ten additional male cases are retained in
`build/arrival-acceptance/artifacts/20261020-200219-251-SuitProtocolArrival/`.
The remaining male cases and all female cases are in
`build/arrival-acceptance/artifacts/20261020-201348-333-SuitProtocolArrival/`.

Per-case JSON and logs contain the selected armor/fit, native endpoint dumps,
material-call counts and captures. `male-hip-recheck-*` captures supplement
obscured Ranger and UC Shock views. The initial instant-reconciliation Crimson
Fleet Assault retake did not show its hip prop; a complete fitted manual repeat
(`male-manual-001ED06C-fixed-hip.*`) does, with preserved red appearance and all
state checks passing. `female-fixture.json`, `male-sex.log` and
`female-after-change.log` establish the fixture/session. The local coverage
manifest is `build/helmet-variants/cases.json`; extracted game assets stay ignored.
See [the game-test instructions](../../test/game/README.md#helmet-variants-and-female-fixture).

An initial runner assertion used the wrong removal scene name. The failed
assertion and its evidence-based correction are both retained. Idle camera
orbit/zoom also spoiled later views in the first run; affected cases were
repeated. A private INI flag was insufficient, so the final captures use an
unfrozen native free camera restored from the pinned save. No Windows keyboard,
mouse or focus automation was used. One setup-only launch was closed before cases.

The first female Cydonia automatic stimulus produced a preference value of 2,
and its worn helmet remained visible despite an unsealed diagnostic. The
original record is retained, and the runner now requires preference 1 before
accepting an automatic observation. The repeat at 1 hides the worn helmet;
the missing hip capture persists separately.

`helmet-variant-results.json` consolidates runtime assertions;
`visual-review.json` records the separate rendered review and its limits.
The final harness result is **failed female presentation acceptance**, while
the scoped runtime checks above passed. Original failed assertions and stimulus
anomalies remain in the evidence.

The tested installed DLL SHA-256 is:
`BF785EE7E49C33924CE4FFD27A7EC6B0702A9005D6EA6185410BDE5A2956944A`.
The owned game and launcher exited. The temporary Papyrus helper was removed
after verifying its staged hash, and the exact pre-test private INI was restored.
`cleanup-receipt.json` records the paths and hashes. The installed production DLL
hash is unchanged.

These are sampled views, not acceptance of exact finger contact, every camera
angle, locomotion, other suits/bodies, DLC, mod overrides or the excluded model
pairs. The current table has no separately verified female model mapping.
