# Automatic companion acceptance — 2026-10-20

Automatic mode now discovers one active human companion with a fitted helmet.
Waiting, dismissal, follower replacement and saved ownership use the independent
actor runtime established by the [manual handoff work](COMPANION_HELMET_HANDOFF.md).
The companion observes its own native breathable/hazard conditions. Player
hotkeys and explicit environment overrides remain independent.

## Accepted local candidate

Native source revision: `9adeea87b36499782c65cccc7eeefe9bd381e6ae`.
Built and installed DLL SHA-256:
`BE556FD93DB2B86165F137EC84418F9F5652332976F7B5AEA8203605F1D81A0F`.
Both new follower discovery and updated native Papyrus scripts compiled and
were deployed with matching bytes. `SuitProtocolFollowers.pex` SHA-256:
`6C9EE9E4B76A931327ABA3D9152D7BBE88D65735BDFD9EB3DB0FE73C6B73FC04`.
`SuitProtocolNative.pex` SHA-256:
`7E1CD43DFC34ABC8506DC66C73BD98E6323DCDF07870E564B8A90820698540D7`.

MSVC releasedbg build and the complete core test suite pass, including stale
follower reports across loads, waiting/ambiguity, independent saved ownership,
and bounded arrival timing. Arrival tests cover independent cells, nonextending
delay, manual responsiveness and sealing without the removal delay.

Live run: `build/companion-acceptance/artifacts/20261021-022209-877-SuitCompanion`.
The UTC directory date differs from the local test date. Starfield 1.16.244.0,
PID `38904`, creation FILETIME `134370229345653260`, native harness session
`6A0FE50D-507C-4B6F-925D-20EDB446AE45`. The runner used copied saves, a private
Settings values directory confirmed in the live Settings log, the shared runner
lock, and native commands/captures without desktop input.

All nine state/lifecycle groups passed:

1. Sarah enrolls from vanilla's active follower role in the exposed seed.
2. Traveling to breathable QASmoke produces automatic removal and hip stow.
3. Shared arrival removal starts at `22:23:46.056` for the player and
   `22:23:46.857` for Sarah: **0.801 seconds** apart.
4. Vanilla's wait command releases Sarah and clears saved ownership.
5. Resume re-enrolls Sarah; a player-only exposed override leaves her unsealed.
6. A private save/load restores automatic ownership and the stowed endpoint.
7. Dismissal releases native presentation and clears the active selection.
8. Explicit release suppresses immediate re-enrollment until the roster changes.
9. Switching to Andreja releases Sarah at `22:24:21.884` before binding Andreja
   at `22:24:22.900`; dismissal then clears Andreja's ownership.

All seven endpoint captures plus `replacement-andreja-clear.png` were reviewed.
They show the worn outdoor helmets, Sarah's suit and hip helmet after arrival,
resume and load, her normal outfit after wait/dismissal, and Andreja's suit and
hip prop after replacement. The first replacement frame partially obscured
Andreja with Sarah; the additional frame separates them. These are static
endpoint observations, not continuous motion acceptance.

`follower-regression.json`, `follower-regression.log`, `events.jsonl`, captures,
`payload.json` and `final-payload.json` retain evidence. Original source save and
sidecar hashes stayed unchanged. The harness terminated only its owned disposable
game and removed all four temporary MO2 directories, with no evidence warnings.
This is not graceful-exit validation. No production Settings values were changed.

The earlier seven-group run on `728f36c` is retained under
`20261021-021032-626-SuitCompanion`. Its test runner initially used the wrong
Settings log filename, then recursively serialized full FileInfo objects while
recording a successful private save. Both runner issues were fixed before the
accepted complete run. Production game code did not need a runtime fix.

## Remaining acceptance

The later [lifecycle follow-up](COMPANION_LIFECYCLE_ACCEPTANCE.md) covers outdoor
door travel, interrupted removal, unloaded release/replacement and settings
changes on a newer DLL, then reruns all nine groups above. The remaining list
below describes the scope at this earlier milestone.

Natural ship airlock travel, returning outdoors with an automatically managed
companion, unloaded release/replacement, long sessions, all fitted equipment,
and every-frame/all-angle animation quality need broader coverage. This run
used vanilla role APIs in a disposable save rather than driving recruitment
dialogue. It does not claim quest-progression or dialogue acceptance.

Held dialogue, anticipatory departure and companion spatial audio remain future
features. Settings mode must be Automatic to use discovery; an existing saved
Manual selection is preserved. The Companion setting defaults enabled.
