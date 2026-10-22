# Installed helmet corrections: local game acceptance

Validated on 2026-10-22 with Starfield 1.16.244.0, SFSE Address Library v21,
OSF Animation 1.5.0, and a production Suit Protocol build (test hooks off).
Runtime fix: `b8f6eef`. Repeatable acceptance tools: `9b431ee`.

The later published-mod test is recorded in
[THIRD_PARTY_HELMET_VALIDATION.md](THIRD_PARTY_HELMET_VALIDATION.md): real UC Pilot
Raised helmets exposed a fixed small-master discovery bug, but their mesh pairs
remain excluded by the exact fitter; their automatic instant fallback passed.

## Result and boundary

Passed the male-player third-person checks in the pinned, disposable QASmoke
save. Constellation (`001E2B17`), Deimos (`00026BF0`) and the private mod fixture
(`05000801` in this load order) all selected their generated external corrections.
Eleven scenes applied the expected correction 26 times to the expected actor,
including every prop reattachment. All final sealed/unsealed states passed.

| Helmet | Generated correction | Routes exercised |
|---|---|---|
| Constellation | `installed-b36c496fddee13a7` | head-to-held, stowed-to-head |
| Deimos | `installed-7f911f6d726f67a1` | head-to-held, stowed-to-head |
| Private offset helmet | `installed-519f3de041b73337` | all five routes, including automatic removal/equip, hold and held reversal |

Reviewed all 160 frames in ten capture sequences and six worn/hip endpoints.
The fixture's shell aligns with the worn model and matches the original Deimos
shell's hand and hip placement. No displaced, missing or doubled helmet was
observed in these captures. Appearance swaps were retained.

No third-party helmet pack was installed. The modded test is an actual private
ESM with new ARMO/ARMA records and new ground/worn NIF paths, generated from the
installed Deimos assets. Every ground geometry is rotated 23 degrees about Z and
translated `(0.037, -0.021, 0.046)` metres. This requires a different correction;
a renamed vanilla path with an unchanged transform would not exercise that.
The installed fitter accepted 13,943 vertices at a maximum residual of
0.038252 mm. No compiled fit or per-form placement was added for the fixture.

This establishes discovery, external loading, correction application and visible
alignment for this modded coordinate-frame case. It does not establish support
for every third-party topology, integrated suit, grip, body, female model or
companion. The existing exact-fit exclusions remain intentional.

## Fixes found during deployment

The first successful baseline load exposed a production crash in
`RuntimeService::DepartureTarget`. The sibling CommonLib mirror's inline cell
iterator compiles references at `+0x88` and the lock at `+0x128`; the verified
1.16.244 layout uses `+0x80` and `+0x118`. It read a bogus array size and
dereferenced a null array pointer on QASmoke's first frame.

Both production departure scanning and the corresponding test diagnostic now
use the engine walker, Address Library ID 63054 / RVA `0xB1E190`. Its entry bytes
are checked before use. The engine owns the read lock, skips unloaded/null
references and invokes the callback synchronously. No dependency mirror was
edited. Existing proof is in OSF RE's `world.cell_references` module; the live
log confirms `loaded cell reference walker verified` and continued gameplay.

The reattachment runner also now accepts hyphenated correction IDs. Fixture
preparation preserves the non-helmet addons and writes Starfield's 0.96 plugin
header with INCC. Early fixture startup failures and the iterator crash remain
in the evidence directory. A crash-reporting child retained log handles after
one failure and caused a separate Settings log-rotation abort; the private
runner now stages its own crash reporter with dialogs/uploads disabled.

## Retained evidence and deployment

Local run directory:

`build/installed-helmet-game/artifacts/20261022-173423-006-SuitHelmetFits/`

- `133803815-installed-helmet-cycles.json` and `.log`: native assertions.
- `visual-review.json`, `endpoints-review.jpg`, `*-sheet.jpg`: completed review.
- `payload.json`, `fit-report.json`, `50-installed.json`: exact test payload.
- `session.json`, `fixture.json`, `logs/`, `result.json`: process/save identity,
  logs and successful cleanup of all four temporary MO2 directories.
- Earlier sibling run directories preserve failures; no acceptance was claimed
  for those runs.

Offline verification: 161 C++ core tests, 20 Python tests, and native catalog
acceptance of 24 corrections plus 12 exclusions in the private fixture.
Regenerating Default after cleanup used all 35 cached pairs and reproduced the
deployed 23 corrections plus 12 exclusions byte for byte.

Deployed to `MO2/mods/Suit Protocol/`, with existing `profiles.json` preserved:

- DLL SHA-256: `86C60046AD4B24C3CCDE6FA4732252AC1F9044889847BDA9131675D609C8C1A8`.
- `SFSE/Plugins/SuitProtocol/HelmetFits/50-installed.json` SHA-256:
  `4F3B5BFEFECFE98B3EBA5EC0A83EF8A4D2F5D1A39E6ADE86A1F57DF3044E40CF`.

Previous production payload: `build/installed-helmet-fits/deployment-backup/`.
Verified binaries: `build/installed-helmet-fits/validated-b8f6eef/`.
The fixture ESM/meshes are private build artifacts and are not part of Git or the
production deployment. The owned game was stopped after review.

## Repeating the check

Use `test/game/build_helmet_fixture.py` with `--installed-report`,
`--mesh-converter` and a new `--output` directory. It reads installed assets and
refuses to overwrite its output. Never distribute the extracted fixture assets.

`tools/Test-HelmetFits.ps1 -Action Start` requires `-BenchDirectory`,
`-FixtureRoot` (the pinned arrival save fixture), `-FixtureMod` (the generated
mod), and `-MeshConverter`. It clones the existing arrival profile into a new
owned profile, generates corrections for that profile, and launches through
local MO2/SFSE. Set `SUIT_TEST_HARNESS` when running from a worktree.

Resolve the fixture's runtime FormID for that load order, then run
`test/game/Run-InstalledHelmetCycles.ps1 -BenchDirectory ... -FixtureFormId ...`.
The script verifies the equipped editor ID and generated fit before accepting a
case. Do not reuse `05000801` blindly in a different load order. Native success
leaves visual review pending; inspect the captured frames separately. Finish
with `Test-HelmetFits.ps1 -Action Stop -Outcome ... -ResultMessage ...` under
the same bench context to preserve evidence and remove the private MO2 payload.

For a published third-party mod, pass its extracted Data root as `-FixtureMod`,
its plugin filename(s) as `-HelmetPlugins`, and the selected armor's canonical
`plugin.esm|001234` identity as `-HelmetRecord`. `-ModProvenance` optionally copies
a JSON download receipt into the run evidence. The preflight requires a generated
correction for that specific record's male worn/ground pair before launch.
The cycle runner accepts `-HelmetFormId` for its actual runtime FormID and reads
the canonical record from the run metadata. `-FixtureFormId` remains an alias.
