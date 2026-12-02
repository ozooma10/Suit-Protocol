# Acceptance checklist

Run against the exact deployed DLL and scene payload. Record hashes, fixture,
mode, helmet pair, actor identities, captures and observed result. Prior results
are indexed in [current status](IMPLEMENTATION_STATUS.md) and the topical evidence
documents; an earlier pass does not qualify a changed binary.

The [2026-10-22 cleanup run](archive/CLEANUP_VALIDATION.md) records completed fitting and
companion lifecycle checks, inspected frame samples and the interrupted automatic
follow-up. The checklist below remains the broader acceptance scope.

## Offline gates

- Build the production plugin with `suit_test_hooks=false`.
- Build and run `suit-protocol-test`.
- Run `python -m unittest discover -s test -p 'test_*.py'` with
  `authoring/requirements.txt` installed. This includes generated-fit freshness.
- Parse changed PowerShell; run `test/HarnessTests.ps1` for harness changes.
- Deploy with Starfield closed, the shared runner lease held, backups and hash
  comparison. Preserve tuned profiles and unrelated files.

## Fresh runtime fitting checks

- Complete all five base scenes for representative measured helmets, including
  Cydonia's material variant, and verify each attach/reattach logs its fit.
- Watch the same prop across stage changes, repeated holds, countermand and
  interruption. Reject resets to identity, doubled correction or duplicate shells.
- Verify head, hand, handoff and hip placement from multiple angles, with hair
  fading and material continuity. Check male and matching female worn models.
- Run player and companion scenes together; reject cross-actor prop mutation.
- Save/load during motion, change equipment, release a companion and interrupt
  with combat/dialogue/loading. Check owned scene, hair and prop cleanup.

## Behavior and presentation

- Manual head -> hand -> held pause -> hip -> hand -> head; countermand from
  held and stowed states. Confirm failed unseal leaves the helmet worn.
- Automatic arrival and real return through a door, clean-moment deferrals,
  timeout fallback, manual override and exposure clearing it.
- Commitment after a completed animated beat; zero disables an active hold.
  Loading, companion stagger and commitment must not consume deferral timeout.
- Companion enrollment, waiting/dismissal/replacement, unloaded cleanup,
  delayed roster recovery and settings changes. Check each actor's own air state.
- Native follower roster: the log shows `roster source -> native`, and
  `[FollowerCheck]` reports agreement (no lasting disagreement) while following,
  waiting, dismissed, without a companion, after a save load and after a ship
  exit with a following companion.
- Native door check: the log shows `door check source -> native`, and
  `[DepartureCheck]` reports agreement on a clear approach, a blocked line of
  sight, a locked door and a companion standing in the ray.
- Native airlock check: the log shows `chamber check source -> native`, and
  `[AirlockCheck]` reports agreement (no lasting disagreement) through an
  outward cycle and return, with and without the companion in the chamber.
- Held dialogue resumes the original scene/speed; new motion waits outside it.
- Approach, pass-by, blocked ray, retreat and rapid activation; airlock outward
  cycle/return; cockpit Get Up versus exposed Exit Ship; breathable/docked travel.
- Natural walking/controller use, hotkey dispatch, camera framing, continuous
  rendered motion and audio. Scripted positions and native readback cannot close
  these gates. Extend hull/station/body/equipment coverage deliberately.

Use [the game script guide](../test/game/README.md) for fixture preparation and
scenario commands. Game launch and interactive acceptance require an explicit
request; an offline cleanup does not establish any of the live results above.
