# Suit Protocol design

Updated 2026-10-22. This document states the player fantasy and the pillars
that the roadmap is cut against. Implementation status lives in
[IMPLEMENTATION_STATUS.md](IMPLEMENTATION_STATUS.md); the remaining validation
is in [ACCEPTANCE.md](ACCEPTANCE.md).

## The fantasy

Your character, and the people around you, handle their helmets the way real
astronauts would, and you never have to think about it.

Suit Protocol is a presentation mod in the same family as animated eating or
holstering mods. Starfield already decides when a helmet should be visible: it
hides the helmet cosmetically in breathable areas and shows it again outside.
Vanilla performs that decision as an instant swap. Suit Protocol performs it as
motion: the helmet comes off into the hand, rests under the arm or on the hip,
and goes back on when the air runs out. The real helmet stays equipped the
whole time, so suit stats, oxygen, hazards, and combat are untouched by
construction.

## Pillars

1. **Invisible by default.** After install there is nothing to configure and no
   key to press. Automatic mode is the shipped default. The toggle hotkey
   survives as a roleplay and photo override; **Hold helmet briefly** is a
   screenshot gesture. Manual mode remains for testing and for players who want
   full control.
2. **Vanilla decides, the mod performs.** Vanilla combines the player's
   `ActorShouldHideSpacesuitHelmetCosmeticBreathable_AV` preference with its
   sealed-environment, atmosphere, and hazard conditions. Suit Protocol observes
   that decision independently of its temporary cosmetic visibility overrides,
   plays the motion, and preserves the player's preference. It never introduces
   its own rule for when a helmet should be worn. The environment classifier, combat
   hold, and ship-exit intent exist to choose a clean moment, not to override
   vanilla.
3. **Never embarrassing.** Once motion is automatic, a clipped or mistimed
   animation that fires unprompted is worse than no animation. When the moment
   is not clean, the mod defers; when it cannot defer, it falls back to the
   vanilla instant swap without playing the motion. A brief contact effect may
   still mark the committed change when presentation is safe. Deferral rules
   outrank motion polish.
4. **No gameplay stakes.** There is no time pressure, no exposure penalty, and
   no cost for being caught unsealed. The instant seal on confirmed exposure is
   simply the vanilla fallback, not an emergency system.
5. **Moments over frequency.** The fantasy lands in a few recurring beats.
   Everything else should stay quiet.

## The beats

Ordered by how often a player sees them.

1. **Arrival in breathable air.** Walking down the ship ramp onto a breathable
   world, or stepping inside a building from an exposed exterior. The helmet
   comes off while the player keeps walking. The free-movement upper-body mask
   supports this today.
2. **Conversation with the helmet in hand.** Starting dialogue in a breathable
   area while the helmet is still held. Helmet under the arm during dialogue is
   the signature image and costs nothing extra once the held pose is stable.
3. **Settling in.** Idle in a safe area: the held dwell ends and the helmet goes
   to the hip.
4. **Leaving for vacuum.** Walking up to a nearby load door can start sealing
   before activation when its actual destination is a confirmed exposed
   exterior. Proximity nominates the exit; sustained movement into the doorway
   and direct line of sight confirm it. Camera direction is irrelevant, and
   passing alongside an exit does not qualify. The player and active
   companion keep their own scenes and deferral rules. Walking away returns to
   indoor policy after the animated state settles. Travel is never blocked, so a
   quick activation or unknown destination can still defer sealing until the
   far side. See [anticipatory sealing](DEPARTURE_SEALING.md) for bounds and evidence.

## Deferral rules

Automatic motion waits for a clean window, or yields to the vanilla swap, when
any of these hold:

- combat, or a drawn weapon;
- sprinting, jumping, jetpack use, or swimming;
- a menu, loading screen, or dialogue camera is active (dialogue may be entered
  with the helmet already held, but motion does not start inside it);
- the actor is seated, in furniture, or in a scripted scene;
- another OSF scene owns the actor;
- the helmet form has no fitted profile and no broad fitting result.

Activating a load door holds an already pending removal through departure;
door fades also suspend automatic motion and its timeout. Keep the committed
helmet state until the destination is known, then reconsider its policy with
a fresh wait; a return outside cancels pending removal.

The existing manual-cycle protections (countermand, interruption cleanup, world
reset, failed-unseal refusal) remain the floor for every automatic path.

## Companions

One active human companion now uses independent protocol/runtime state and
its own environmental conditions. Exact ground/worn pairs qualify fitting;
nearby actors and crew are not enrolled by proximity. Both actors retain their
own scenes, cosmetic ownership and cleanup. Shared automatic motions in the
same breathable cell are staggered by two seconds. See
[companion implementation](COMPANION_IMPLEMENTATION.md).

## First person

**2026-10-22 direction:** equip and unequip must feel like actions in first
person. The user explicitly wants no overlay or ongoing experience of wearing
a helmet. Nothing should persist after either transition. This supersedes the
earlier sealed muffle, visor frame and breath-fog proposal.

The audio-only prototype in `a64bee9` was rejected during its private game test:
spaced enclosed-air clips read as random sound. Their scheduling and assets are
now removed. State-driven contacts and the release tail remain, paired with the
approved brief visual pulse. See [first-person validation](FIRST_PERSON_VALIDATION.md).

The first-person layer remains release gate 1 because the helmet motion needs
to register for players who cannot see the third-person animation. The current
implementation uses a faint cool-colour pulse at the committed contact: strength
0.20 on equip and 0.14 on removal, held for 60 ms then fading out within
0.35 / 0.28 seconds respectively.
The original 0.08/0.04 immediate fade was imperceptible to the user in normal
play, despite measurable pixels in the test room; the stronger tuning is a new
candidate, not an accepted first-person experience.
It owns one temporary application of a vanilla colour modifier, then removes
only that instance. It needs no ESM, helmet overlay or first-person arms.
Private first-person animated and instant-fallback checks passed, including
restoration and coexistence with another application of the same modifier.
Broader lighting/readability and the combined action's feel remain acceptance
work; see the [implementation evidence](FIRST_PERSON_VALIDATION.md).

No fog, blur, vignette, persistent tint or FOV change belongs in this layer.
The sampled native camera shake was rejected as an uncontrolled impact-like
motion. Even brief colour changes must preserve readability and the
no-gameplay-stakes pillar. Effects follow committed presentation changes,
including the instant fallback; restoring an existing state creates no action.
The pulse is player-only and first-person-only. Unavailable presentation,
loading, dialogue, photo mode, menus, combat and the aiming guard suppress it
without delaying the helmet change or replaying the effect later. Exact timing
and lifecycle cancellation have C++ coverage; not every native guard has a live
game acceptance result yet.

Arm animation in first person is a separate, later question. It depends on
whether OSF Animation can play upper-body scenes on the first-person skeleton.
That is unverified and should be tested before it is planned; it does not gate
release.

## Roadmap

Implemented: third-person head/hand/hip scenes, Automatic as the default,
19 measured model pairs, one active companion, held dialogue, commitment,
approach sealing, airlock cycles and cockpit exposure handling.

Release gates. Both must be met before a public release:

1. **First-person equip/unequip effects.** Committed seal/release contacts and a
   brief unobstructive visual accent, with nothing persistent while sealed. See
   [first person](#first-person) for why this gates release rather than
   following it. Pulse implemented and tested in a disposable game session;
   perceptual acceptance and broader readability remain open.
2. **Fresh visual acceptance** of runtime fitting and natural movement/controller
   feel, including continuous motion through arrival/departure and interruption.
   A presentation mod's reputation is set by its worst observed frame, so this
   gate is about the absence of bad frames, not the presence of good ones.

After release:

3. Broader helmet/body, ship/station and natural long-load coverage.
4. Investigation of first-person skeleton support for arm animation.
5. Companion spatial audio, flashlight intent and demonstrated unsupported model cases.
6. A player-facing modded-helmet compatibility page that accepts profile
   submissions from other authors.

Positioning, naming and launch material are in [MARKETING.md](MARKETING.md),
which is where gates 1 and 2 come from.

## Out of scope

Oxygen or hazard changes, suit stat changes, new UI beyond the OSF Settings page,
and any rule that disagrees with vanilla about whether a helmet is worn.
