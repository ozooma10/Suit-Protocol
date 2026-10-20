# Per-model helmet alignment

Implemented 2026-10-20 on `hair-only-fade`. The native DLL and core suite build
and pass. All 19 shipped corrections were checked against extracted vertices;
maximum residual is **0.075095 mm**. This candidate has not been deployed or
visually accepted in game.

## Selection and coverage

`authoring/helmet-model-fits.json` contains the 19 exact male ground/worn pairs
from the [survey](HELMET_FIT_SURVEY.md), covering 49 base-game armor records.
The table is keyed by both full model paths. Comparisons accept case, slash and
optional `Data/Meshes/` prefix differences; matching filenames alone is insufficient.
Different armor forms sharing the same verified pair receive the same correction.

The runtime requires a standalone helmet and one unambiguous helmet-slot armor
addon. The built-in table currently applies to male actors only. The survey did
not establish female fallback geometry, so this change does not extend automatic
coverage to those rigs. The existing Constellation form fallback and explicit
user profiles retain their previous eligibility.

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

Live acceptance should cover a large translation correction (Assault/Cydonia),
an ordinary exact fit (UC Pilot), and Constellation: seated swap, hands during
motion, hip pickup/drop, held-to-head countermand, interruptions and equipment
changes. The common arm/finger animation does not adapt to different shell
shapes, and the offline fit does not establish finger contact or hair clearance.
