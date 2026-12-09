# Suit Protocol

SFSE plugin providing transactional animated helmet presentation, grounded belt-carabiner stowing, and companion helmet handling for Starfield (built on OSF Animation Engine Services 1.0, Scene ABI 2.0, Persistence API 1.0, and OSF Settings 1.0).

Keep Suit Protocol **pluginless** (zero `.esm` files) and use vanilla `materialsbeta.cdb` material paths for shipped NIF assets so no `bLoadLooseFiles:Materials` INI setting is required.

## Build & Verification

- **Plugin DLL:** `xmake build -y "Suit Protocol"` (mode `releasedbg`).
- **Deploy to MO2 (only when Starfield is closed):** `xmake build -y suit-protocol-deploy` (copies DLL/PDB and `dist/**` to `XSE_SF_MODS_PATH/Suit Protocol`).
- **Offline test suites (run after native/asset changes):**
  - `xmake build -y suit-protocol-test && xmake run suit-protocol-test`
  - `xmake build -y suit-protocol-fit-check && xmake run suit-protocol-fit-check dist\SFSE\Plugins\SuitProtocol\HelmetFits\60-vanilla-reviewed.json`
  - `xmake build -y suit-protocol-grip-check && xmake run suit-protocol-grip-check dist\SFSE\Plugins\SuitProtocol\grip-library.json`
  - `xmake run suit-protocol-grip-check dist\SFSE\Plugins\SuitProtocol\grip-library.json --first-person`
- **Release packaging:** `packaging\build-archive.ps1` stages only its explicit `$distFiles` allowlist; keep it updated whenever new assets are added under `dist/`.
- **Authoring scripts:** Reproducible asset/animation/foley generators live under `authoring/`; keep scratch scripts and temporary renders outside the repo.

## Git workflow

- **Commit as we go:** Create small, focused, descriptive git commits after each verified milestone, feature slice, or bug fix rather than leaving large uncommitted diffs across iterations.
- **Verify before committing:** Ensure relevant builds and tests pass, inspect `git status` / `git diff --cached` so stray or unrelated files are never included, and keep commit messages concise and imperative.
- **Never push** (`git push`) unless the user explicitly asks.
