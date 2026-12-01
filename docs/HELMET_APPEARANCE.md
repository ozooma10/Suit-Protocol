# Helmet clone appearance

The 2026-10-20 alignment run found Cydonia's yellow equipped helmet turning
gray/white when carried. Both the Suit Protocol hip proxy and OSF Animation's
held prop use `Clone3D(nullptr, ...)` to obtain the ground model. The null
requester is necessary: an actor requester produces a skeleton without geometry.

The fix applies the native model/instance material operation to each
private clone. It does not edit armor forms, materials, meshes, or OSF Animation.
Only verified ground/worn model pairs receive the operation; the native
sex-aware worn-model selector now permits matching female actors too. Mark I
stays excluded. The five supported scene IDs are built in.

`HelmetAppearance.cpp` checks the current executable's Address Library mapping,
function bytes and armor instance layout before calling. Inventory instance data
is retained from the equipped entry. Hip clones are rebuilt after helmet equipment
changes, including same-form replacements. Scene props receive a new
`suitprotocol.helmet.apply_appearance` cue at each attach frame. OSF's timed-mark
dispatcher finishes actions before cues. The callback checks ownership of the
player's scene and searches only the hand carrier subtree; ambiguous props are
rejected. Material swaps run once per prop; model fitting runs on every attachment cue.
Retained references are cleared
when the scene ends, is stopped, or the world resets.

All original clips, transforms, attach/destroy frames, sounds and presentation
cues are retained. The five base scenes carry every fit/appearance cue.
The 2026-10-22 runtime-fitting change still needs fresh live acceptance; the
results below describe the preceding generated-scene builds.

The [subsequent variant/female baseline](archive/HELMET_VARIANT_VALIDATION.md) covers the other
30 male records and all 49 records on a female fixture. Male variant coverage is
complete within this table. That build bypassed both model fitting and material
restoration for female actors. The [female follow-up](archive/FEMALE_HELMET_VALIDATION.md)
fixes that guard and the stale world-transform problem behind missing hip props.

## Validation

- DLL build: passed.
- C++ core suite: passed.
- Python fit/scene checks: five passed, including same-frame appearance coverage
  for every attach in all base and generated scenes.
- In-game acceptance: passed for one representative armor from each of the 19
  verified male model pairs on Starfield 1.16.244.0. All removal/equip cycles
  selected the expected fit and reached idle unsealed/sealed endpoints.
- Cydonia's yellow band and details remain visible during removal, holding,
  hip stow, equip and automatic removal. Rendered captures were inspected;
  native-call completion alone was not used as visual evidence.
- Five additional native checks passed: held countermand, equipment replacement
  after prop creation and material application, Mark I exclusion, Cydonia
  automatic removal, and re-equipping the same Cydonia armor form.
- Equipment interruption cleared the scene and restored hair opacity. Mark I
  selected no fitted scene and received no appearance operation.

The test used the native SFSE command mailbox and owned-process WGC captures in
the private MO2 arrival profile, with a disposable male QASmoke fixture. No
keyboard, mouse or focus automation was used. Sampled head and hip captures for
all 19 pairs showed coherent placement without gross detached or duplicate
props. This does not validate all 49 armor variants, skins, female models,
other bodies/suits, every camera angle, precise finger contact or all possible
interruptions. The owned test game exited and the harness recorded a passed run.

Evidence is under
`build/arrival-acceptance/artifacts/20261020-194239-263-SuitProtocolArrival/`.
`helmet-appearance-results.json` records model/form IDs, checks, visual review
and the tested DLL hash. The folder also contains per-model state snapshots,
logs, capture bursts, the five final check records and reproducible scripts.

The canonical engine findings are in the adjacent OSF RE repository's
`tools/ghidra/context_repo/modules/rendering.helmet_clone_materials.json`.
Static investigation artifacts are local under `build/helmet-appearance/`.
The previous deployed payload is backed up at
`build/helmet-appearance/deployment-20261020-154237/before/`.
All 16 installed payload files were hash-verified against the build, and the
existing installed profile was verified unchanged. The receipt is
`build/helmet-appearance/deployment-20261020-154237/deployed-final.json`.
That run tested the DLL in `C:\Modding\Starfield\MO2\mods\Suit Protocol`
with SHA-256 (superseded by the female follow-up):
`BF785EE7E49C33924CE4FFD27A7EC6B0702A9005D6EA6185410BDE5A2956944A`.
