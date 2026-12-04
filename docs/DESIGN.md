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
   vanilla instant swap silently. Deferral rules outrank motion polish.
4. **No gameplay stakes.** There is no time pressure, no exposure penalty, and
   no cost for being caught unsealed. Confirmed exposure animates the seal like
   any other decision, with the vanilla instant swap as its fallback; it is not
   an emergency system.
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

The initial release is third person only. First person is out of scope for it;
the mod page and trailer state that plainly so a first-person player knows
before installing.

The layer below is the planned first step afterwards. It carries the fantasy
from inside the helmet, needs no animation and no first-person skeleton support,
and is not implemented:

- seal and release sounds;
- a short audio muffle while sealed, lifted on removal;
- a faint visor frame or breath fog that fades in when sealed and out when open;
- a small camera dip during the motion.

The muffle does the most work: it makes the inside of the helmet a different
acoustic space, which is what lands the threshold beat with no visible arms.

A private Constellation prototype plays native first-person removal and equip
idles on Starfield's stock graph. Removal commits when the hands take the
helmet. Equipping hides the hip copy at pickup and commits the worn helmet
when the rim passes the eyes. Switching to third person during the lift
returns the helmet to the hip. Switching after it seats leaves it on the head.
Both idles are baked from Suit Protocol's third-person Lin and hip clips onto
Starfield's first-person arms. The idle carries the vanilla Constellation animation
object on the right wrist. The player retains control of the camera.
See the [in-game prototype](../test/game/first-person/README.md).

## Roadmap

Implemented: third-person head/hand/hip scenes, Automatic as the default,
19 measured model pairs, one active companion, held dialogue, commitment,
approach sealing, airlock cycles and cockpit exposure handling.

The initial release is third person only. First-person support is deliberately
not in scope for it; see [first person](#first-person).

Release gate:

1. **Fresh visual acceptance** of runtime fitting and natural movement/controller
   feel, including continuous motion through arrival/departure and interruption.
   A presentation mod's reputation is set by its worst observed frame, so this
   gate is about the absence of bad frames, not the presence of good ones.

After release:

2. The first-person audio/visor layer.
3. Broader helmet/body, ship/station and natural long-load coverage.
4. Investigation of first-person skeleton support for arm animation.
5. Companion spatial audio, flashlight intent and demonstrated unsupported model cases.
6. A player-facing modded-helmet compatibility page that accepts profile
   submissions from other authors.

Positioning, naming and launch material are in [MARKETING.md](../packaging/nexus/MARKETING.md).

## Out of scope

Oxygen or hazard changes, suit stat changes, new UI beyond the OSF Settings page,
and any rule that disagrees with vanilla about whether a helmet is worn.
