# Sampled production motion checks

Run `20261022-034306-463-SuitCompanion` used the installed production DLL
`696F3E71644CB3A9D4A3E08D8FEFE2F3B7A34FB44DAD5A592DB6BCDADC8DD11D`.
No guarded native override or production behavior change was used.

The private QASmoke fixture framed the male player in profile and Sarah from
the front. An unfrozen free camera and native mailbox commands required no
keyboard, mouse, or focus transfer. Explicit production requests exercised
normal-speed equip, manual removal/hold/stow, and companion release one second
into removal. These simultaneous manual requests bypass automatic stagger;
they do not constitute another stagger measurement.

Eight sequences were retained, including setup/repeat cycles. Each contains
33 timestamped WGC frames over 11.34–11.39 seconds, roughly 350 ms apart, at
2562 by 1441. A second removal capture starts eight seconds later to cover the
longer stow finish. This is sampled visual coverage, not every rendered frame
or continuous video. Native endpoints are checked separately after capture.

Reviewed sequences:

- `234655-capture`: paired equip. Helmet moves from hip through the hands to
  the head; hair is hidden for the worn result. The early runner's name was
  overwritten by the dot-sourced helper's parameter; subsequent names use a
  separate `SequenceName` parameter.
- `234825-paired-removal`: removal and held motion, with hair restored after
  lifting. Its initial assertion incorrectly expected `head_to_stowed`; manual
  requests use `head_to_held`. The assertion now accepts that route, and
  `235030-paired-removal-repeat` passed both actor/end-state checks.
- `235217-removal-stow-tail`: overlapping later coverage confirms the player's
  hip handoff and both actors returning to idle. Sarah's final hip placement is
  obscured by the frontal view and relies on native state, not this image.
- `235305-release-during-removal`: Sarah's owned motion ends and vanilla
  clothing returns; no held prop remains visible. The player's independent
  removal continues through to the hip.

No persistent helmet or hair artifact was visible in those sampled views.
Fine clipping between sampled frames, audio, natural locomotion, controller
feel, other helmets/body shapes, and Sarah's obscured hip remain outside this
acceptance. No animation-speed adjustment was used.

An attempted private 720p setting did not resize the game's window and was
removed from the helper. The runner instead computes a bounded frame count
from the observed window size. The original save and cosave hashes were
verified unchanged. The owned game closed normally and its four registered
temporary MO2 directories were removed. Structured results, PNGs, contact
sheets, native logs and `visual-review.json` remain in the run directory.

Reusable entry points: `tools/Test-Companion.ps1 -Automatic -MotionCapture`
and `test/game/Run-VisualSequence.ps1 -SequenceName <label>`, with `-Sealed`,
`-ReleaseCompanion`, and optional `-CaptureDelaySeconds` for tail coverage.
Start in the observed, framed breathable fixture with both actors settled in
the opposite state; the runner refuses a mismatched baseline. Visual review
remains an explicit step rather than an automatic consequence of passing state
assertions.
