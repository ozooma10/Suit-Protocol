# Held dialogue — 2026-10-20

An already-held helmet now stays in hand through dialogue for the player or the
managed companion. The same scene resumes afterward and completes its stow.
Dialogue does not start a new removal/equip animation. This implements the
conversation beat from [DESIGN.md](DESIGN.md), using the existing held stage.

## Implementation and build

Native source: `461217d418bde6dfe69d746145ee848a176e9182`.
Built/installed DLL SHA-256:
`29DCFF03D34F60EE84AABA6F23CD1B1223F03CF9C93C4B8931BA9173A8063DBF`.
MSVC releasedbg build and all **113 core test groups** passed. Seven new groups
cover held removal and the standalone gesture, original-speed restoration,
independent actors, pre-held refusal, pause/resume failures, external speed
changes, hard interruptions, exposure, stale cues and world-reset invalidation.

The protocol pauses only after the authored held cue, in breathable air, with
the worn helmet already hidden. An unseal transition must also be committed.
The engine adapter verifies the exact actor/scene ownership before using the
existing Engine API's scene speed controls. It stores the prior speed and only
restores it if that scene is still paused. A failed pause/resume settles the
presentation; cleanup never resumes an ended or retired-world scene.

Combat, weapon draw, furniture and competing scenes take precedence over
dialogue. Loading, equipment changes, release and other existing interruption
paths still cancel the pose. Each actor owns its own pause; no new persistent
record, authored scene, animation asset or setting is required.

## Live fixture

Artifacts: `build/companion-acceptance/artifacts/20261021-033708-953-SuitCompanion`.
Starfield 1.16.244.0; PID `16828`; creation FILETIME `134370274336480955`;
native harness session `49892DC3-A7A8-4B38-86A4-2A79AC7735ED`.
The UTC folder date differs from the local test date. Tests use copied saves,
private Settings values, the shared runner lock and native commands/WGC capture.
No desktop input or focus command was sent. Starfield was foreground in these
observations, so this run does not itself prove continued background rendering.

The initial `233906-held-dialogue.json` attempt timed out because its observer
looked for `DialogueMenu` in the harness's selected-menu summary, which omits
that menu. A screenshot and native actor state confirmed that dialogue was open
and the helmet was held. The test now uses fresh native availability diagnostics
for dialogue open/close. That failed attempt remains retained.

The first corrected run, `234149-held-dialogue.json`, passed real held dialogue
and resumed stow, refusal of a new removal during dialogue, and independent
player ownership when Sarah is released mid-conversation. The held screenshot
shows Sarah's helmet under her arm, visible hair and face, and dialogue choices.
Her post-dialogue front view obscures the hip prop. The release view shows her
native outfit; the player is outside that camera and has runtime evidence only.

The final runner in `2e31176` also observes the actual automatic
`head_to_stowed` scene after breathable arrival before opening dialogue.
`234707-held-dialogue.json` passes all four groups:

1. Automatic arrival removal remains in its held stage through six seconds of
   dialogue, then completes the stow after exit.
2. An explicit removal keeps the same scene handle through dialogue; native
   speed writes are `0.000` on entry and `1.000` on exit.
3. A new removal request while already in dialogue is refused, leaving Sarah
   sealed with no active scene.
4. Both actors can hold independently; releasing Sarah during conversation
   restores her native outfit while the player's scene stays paused and later
   completes normally.

All four final dialogue captures were reviewed. Both held views show Sarah's
helmet under her arm and normal visible face/hair. The after-exit and release
views retain the same framing limits as the first corrected run above.

`234332-companion-lifecycle.json` also passes all eight unloading, settings and
actual-door groups from the [lifecycle follow-up](COMPANION_LIFECYCLE_ACCEPTANCE.md).
All six static captures were reviewed: native outfit after disable, suit/hip
helmet after return, sealed outdoor endpoints, and bare heads/suits after indoor
return. The final front view obscures hip props.

After another copied-seed reload, `follower-regression.json` passes all nine
enrollment, waiting/resume, save/load, dismissal, explicit-release and replacement
groups on the same DLL. The shared arrival start gap is **0.810 seconds**.
All seven captures were reviewed: sealed outside, suited with a hip helmet after
arrival/load, and native outfit after waiting/dismissal. Resume obscures Sarah's
hip; replacement partly obscures Andreja, so that frame does not qualify her
full hip placement. The combined final coverage is **21 live groups** (4 + 8 + 9).

All three runners verified unchanged original save/sidecar hashes. The owned
game closed normally at `03:51:36 UTC`, exit code **0**. The four registered
temporary MO2 directories were removed with no evidence warnings. Production
Settings values were not edited. `payload.json`, `final-payload.json`, native
events, result files, source copies and captures retain the build/run evidence.

## Acceptance limits

These are scripted activation/exit calls in a disposable Sarah/Constellation
fixture. Dialogue options were not selected. Broad quest dialogue, alternate
conversation cameras, every fitted helmet, long sessions and continuous motion
quality still need acceptance. Static images do not prove every transition frame
or the feel of natural player input. Anticipatory departure and companion
spatial audio remain future features.
