# Suit Protocol

SFSE plugin providing transactional animated helmet presentation, and companion helmet handling for Starfield (built on OSF Animation).

Keep Suit Protocol **pluginless** (zero `.esm` files) and use vanilla `materialsbeta.cdb` material paths for shipped NIF assets so no `bLoadLooseFiles:Materials` INI setting is required.

## Build & Verification

- **Plugin DLL:** `xmake build -y "Suit Protocol"` (mode `releasedbg`).
- **Deploy to MO2 (only when Starfield is closed):** `xmake build -y suit-protocol-deploy` (copies DLL/PDB and `dist/**` to `XSE_SF_MODS_PATH/Suit Protocol`).
- **Native tests (run after native/asset changes):** `xmake test -y`. Targets are in `test/xmake.lua`.
- **Full offline check:** `tools\Test-SuitProtocol.ps1` adds the Python, harness and timing suites.
- **Release packaging:** `packaging\build-archive.ps1` stages only its explicit `$distFiles` allowlist; keep it updated whenever new assets are added under `dist/`.
- **Authoring scripts:** Reproducible asset/animation/foley generators live under `authoring/`; keep scratch scripts and temporary renders outside the repo.

## Docs

- Keep docs short and plain, and describe only how things work now. Update an existing file before adding a new one.
- Don't commit validation logs, status reports, plans, hashes or dated findings. Put those in the commit message or `build/`.

## Git workflow

- **Commit as we go:** Create small, focused, descriptive git commits after each verified milestone, feature slice, or bug fix rather than leaving large uncommitted diffs across iterations.
- **Verify before committing:** Ensure relevant builds and tests pass, inspect `git status` / `git diff --cached` so stray or unrelated files are never included, and keep commit messages concise and imperative.
- **Never push** (`git push`) unless the user explicitly asks.
