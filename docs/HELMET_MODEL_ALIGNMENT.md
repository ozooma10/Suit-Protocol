# Per-model helmet alignment

Implemented 2026-10-20 on `hair-only-fade`. The native DLL and core suite build
and pass. All 19 shipped corrections were checked against extracted vertices;
maximum residual is **0.075095 mm**. Deployed to the local MO2 Suit Protocol mod
and tested in game on 2026-10-20. The initial sampled geometry and native state
checks passed. The subsequent [appearance fix](HELMET_APPEARANCE.md) resolved
Cydonia's carried/worn material mismatch and covered one armor per model pair.
The broader [variant baseline](HELMET_VARIANT_VALIDATION.md) exposed female
selection and stowed-visibility failures. The fixes and current native-harness
acceptance are recorded in [female helmet validation](FEMALE_HELMET_VALIDATION.md).

## Selection and coverage

`authoring/helmet-model-fits.json` contains the 19 exact male ground/worn pairs
from the [survey](HELMET_FIT_SURVEY.md), covering 49 base-game armor records.
The table is keyed by both full model paths. Comparisons accept case, slash and
optional `Data/Meshes/` prefix differences; matching filenames alone is insufficient.
Different armor forms sharing the same verified pair receive the same correction.

The survey admits only standalone helmets. The runtime requires exactly one
addon matching the full ground/worn pair, allowing separate caps and lights.
CommonLib's slot fields read zero on live 1.16.244 armor forms, so runtime
selection does not rely on those fields. The runtime now calls the verified
native sex-aware ARMA selector before looking up the pair. A female actor can
use a measured pair when the engine selects that exact worn model, including
its empty-female-field fallback. A distinct, unmeasured female model remains
unsupported. No geometry equivalence is inferred from filenames or absent
survey fields. The existing Constellation form fallback and explicit user
profiles retain their previous eligibility.

All eight approximate pairs remain outside the table, including Mark I, the
child Explorer, Space Trucker, Recon, Va'ruun, Groundcrew, Crimson Fleet Charger
and Sniper. Integrated suits and creature skins are also outside this feature.

This is model-path selection, not live geometry hashing. Loose files or mods
replacing geometry at a vanilla path can invalidate a stored fit. Input NIF and
shell-mesh hashes are retained for offline reproduction. Instance model/material
swaps and race-dependent addon selection remain outside the measured scope.

## Transform and scene contract

The contact AFs already carry the Constellation alignment. For a model with
head transform `H`, the extra prop-local correction is:

```text
D = inverse(H_constellation) * H
scene prop = carrier * D
hip proxy = profile placement * D
```

Translations are metres. Rotations are standard column-vector matrices during
composition. The scene generator converts `D` to OSF's XYZ degree convention;
OSF transposes it into native storage. The hip path performs the same composition
in authored space and transposes once when assigning `local.rotate`.
For a scaled profile, translation is `t_profile + scale_profile * R_profile * t_D`.

`build_helmet_model_fits.py` generates:

- `src/Core/HelmetModelFits.generated.h`: immutable model pairs and corrections.
- `dist/OSF/SuitProtocol/helmet-model-fits.osf.json`: 95 unlisted scene variants,
  five per model, with `.fit.<id>` IDs and fitted prop templates.

Variants retain the `helmet` instance ID, equipped-item source, carrier node,
all clips, stage order, cue frames, sound tracks, cleanup and masks. Only the
attachment template selection differs. No AF is regenerated and no Animation
API or dependency source changes are required.

`StartPlayerScene` selects the corresponding variant. A missing variant produces
the existing scene-start failure behavior; it does not silently play the
uncorrected base scene. The same correction applies to inherited hip and handoff
placements, including each interpolation sample during settling. Each placement
starts from its original profile, so corrections do not accumulate when hiding,
showing or rebinding a proxy.

Explicit per-form profiles retain their final user-authored hip/handoff
coordinates. They may still use a verified fitted scene prop. An explicit
`integrated` or `unsupported` classification vetoes built-in fitting. Custom
scene settings disable this built-in selection because their prop transforms
are unknown. Profile polling and the existing reload behavior are unchanged.

## Mark I investigation

The prior 20.448 mm maximum is not merely a nearest-vertex sampling artifact:

| Measurement | Result |
|---|---:|
| Vertices rigidly weighted to `C_Head` | 5,776 |
| Vertices more than 1 mm from any ground vertex | 66 |
| Remaining 5,710 vertices: maximum error | 0.042116 mm |
| Outliers still more than 1 mm from any ground triangle | 50 |
| Maximum point-to-triangle error | 20.447917 mm |

The check includes both ground geometries, shell and visor, and checks triangle
interiors and edges as well as vertices. The outliers are spatially concentrated,
while most of the shell agrees closely. A projection plot and exact vertex
indices are saved under `build/helmet-fit-survey/mark1/`.

This establishes a local surface mismatch under the otherwise close fit. It
does not establish that the unmatched geometry is invisible or safe to discard.
Mark I remains excluded; the generator refuses approximate fits or exact fits
above 0.1 mm. Accepting it later requires a justified geometry selection or
separate asset treatment and a new verification result.

## Verification and reproduction

```powershell
python authoring/build_helmet_model_fits.py --check
python -m unittest discover -s test -p test_helmet_model_fits.py -v
xmake build -y 'Suit Protocol'
xmake build -y suit-protocol-test
xmake run suit-protocol-test
```

With the original local extracted assets and a working MeshConverter wrapper:

```powershell
python authoring/verify_helmet_model_fits.py --mesh-converter $converter
python authoring/inspect_helmet_fit.py --mesh-converter $converter --plot
```

Checks passed for path matching and exclusions, explicit classification vetoes,
rotated/scaled placement composition, native table versus scene Euler transforms,
all 95 variants' complete scene contracts, generated-file freshness, rejection
of unverified data, and point-to-triangle calculations. Real-asset verification
checks the input hashes before applying each shipped scene correction to its
selected vertices.

`build/helmet-fit-survey/shipped-fit-verification.json` records each residual.
Packaging includes the generated scene file in its allowlist. Build alone does
not deploy.

## Local deployment and live checks (2026-10-20)

Deployment used `xmake build -y suit-protocol-deploy`, with the previous complete
mod backed up under `build/helmet-model-live/deployment-20261020-144635/before/`.
The existing `profiles.json` was preserved. The final installed DLL has SHA-256
`ACF4310C7BB81BCA184D868584685DF8C3E6DF300521706A6ACFF362B22F3A75`;
the generated scene file has SHA-256
`09797C503183655E248A3F554BFC6C9D0D2358C4CD8A061F0A25EDB3C948F32C`.
`deployed-final.json` in that backup directory verifies the final payload against
the source build and dist files.

The owned local session used the private `Suit Protocol Arrival Testing` MO2
profile, a fresh copy of the pinned QASmoke fixture, and a male player wearing
the orange mining suit. Equipment changes, camera setup, animation requests and
diagnostics used the SFSE harness's native command mailbox. Captures came from
the harness's owned-process capture helper. Computer Use was briefly used for
window discovery/foregrounding early in the run; it was unnecessary and was
removed from the workflow. Future runs should use the native harness directly.

The first live attempt exposed a selection bug: CommonLib's ARMO and ARMA slot
fields returned zero, so the slot guard rejected all surveyed pairs. The runtime
now requires exactly one complete ground/worn pair match among all addons.
The DLL was rebuilt, core tests passed, and the revised payload was deployed
before the fresh session below. The private-profile helper also now discovers
the installed Address Library by the current executable version instead of a
hardcoded mod folder name.

| Check | Result |
|---|---|
| Constellation `001E2B17`, fit `bafccd400b70` | Fitted removal/equip completed; sampled head lift, held placement and seating aligned. |
| Cydonia `0003B424`, fit `e2001f76ba3b` | Fitted removal/equip completed; sampled head/hand alignment and rear hip placement looked coherent. Automatic removal selected `head_to_stowed.fit.e2001f76ba3b` and completed without a new fallback. |
| UC Pilot `0016640F`, fit `80ea4d14373a` | Fitted removal/equip completed; sampled head/hand placement, seating and rear hip position looked coherent. |
| UC Pilot held countermand | Native state reached `helmetHold=true`; reversal selected `held_to_head.fit.80ea4d14373a` and ended sealed with no active/pending request or held helmet. |
| Equipment change during removal | Unequipping UC Pilot before commit cancelled its scene and reconciled the replacement; hair alpha returned to 1 and no active/pending request remained. |
| Mark I `0001754F` exclusion | `model alignment: none`, `fitted=false`, `NO_FITTED_PROFILE`; automatic hiding used the existing instant swap without starting a fitted scene. |

**Visual issue found in this first run:** Cydonia's equipped yellow variant becomes a plain
gray/white carried prop. Its seating capture includes a mottled overlap during
the handoff, then the yellow worn appearance returns. The measured geometry
correction does not copy the equipped instance's material treatment. This run
does not establish when that appearance issue was introduced. The deployment
is retained for review, but the run is recorded as `failed` for full visual
acceptance rather than reporting a clean visual pass.

Evidence is under
`build/arrival-acceptance/artifacts/20261020-185037-344-SuitProtocolArrival/`.
`helmet-alignment-results.json` records the focused checks. The run also includes
payload hashes, native command receipts, state snapshots, logs and PNGs.
Constellation removal frames are named `capture*.png` because the first capture
script's name was overwritten when dot-sourcing the helper. The Cydonia removal
burst timed out after publishing 11 of 16 requested frames; its saved frames
and completed native scene are partial visual evidence, not a successful burst.
Subsequent targeted eight-frame bursts completed. Both earlier launch attempts
remain recorded separately. The owned game and MO2 launcher exited after testing.

These are sampled checks on three models, one actor and one suit. They do not
accept all 49 armor records, every camera angle, exact finger contact, hair
clearance, or every interruption path. The common arm/finger animation does not
adapt to different shell shapes. This first run left the Cydonia material issue
and broader visual review open. The follow-up resolves the material mismatch and
samples all 19 verified model pairs; evidence and remaining limits are recorded
in [HELMET_APPEARANCE.md](HELMET_APPEARANCE.md).
