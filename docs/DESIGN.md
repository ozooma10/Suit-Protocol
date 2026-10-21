# Suit Protocol design

Updated 2026-10-16. This document states the player fantasy and the pillars
that the roadmap is cut against. Implementation status lives in
[IMPLEMENTATION_STATUS.md](IMPLEMENTATION_STATUS.md); the current engineering
milestone lives in [PLAN-helmet-route.md](PLAN-helmet-route.md).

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
   vanilla instant swap silently. Deferral rules outrank motion polish.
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

Companions and crew should perform the same beats. The OSF Scene API accepts any
`RE::Actor`, so the scene mechanism is not the blocker. The real prerequisite is
helmet fitting: the player chooses their own helmet and per-form profiles work,
but companions wear whatever they are given. Broad helmet fitting and ARMA model
loading therefore move from future work to a prerequisite for companion support,
and per-actor protocol state is needed so a companion's motion never interferes
with the player's.

## First person

Arm animation in first person depends on whether OSF Animation can play
upper-body scenes on the first-person skeleton. That is unverified and should
be tested before it is planned. The cheaper layer carries most of the fantasy
from inside the helmet and needs no animation:

- seal and release sounds;
- a short audio muffle while sealed, lifted on removal;
- a faint visor frame or breath fog that fades in when sealed and out when open;
- a small camera dip during the motion.

## Roadmap

1. Finish the player third-person motion on the vanilla Constellation helmet
   (current milestone).
2. Automatic mode with the deferral rules above, shipped as the default.
3. The arrival beat: ship ramp and building entry, with motion during movement.
4. First-person audio and visor layer.
5. Companions, once broad helmet fitting exists.
6. Anticipatory sealing before ship exits and airlocks.

## Out of scope

Oxygen or hazard changes, suit stat changes, new UI beyond the OSF Settings page,
and any rule that disagrees with vanilla about whether a helmet is worn.
