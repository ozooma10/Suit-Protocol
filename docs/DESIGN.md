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
4. **Leaving for vacuum.** Cycling a vanilla airlock outward starts sealing
   on the activation, and cockpit Exit Ship seals during travel, when the
   destination is a confirmed exposed exterior. An ordinary load door gives no
   advance signal, so the equip plays on the far side. The player and active
   companion keep their own scenes and deferral rules. Travel is never
   blocked. See [airlock cycles](AIRLOCK_CYCLES.md).

## Deferral rules

Automatic motion waits for a clean window, or yields to the vanilla swap, when
any of these hold:

- combat, or a drawn weapon;
- sprinting, jumping, jetpack use, or swimming;
- a menu, loading screen, or dialogue camera is active (dialogue may be entered
  with the helmet already held, but motion does not start inside it);
- the actor is seated, in furniture, or in a scripted scene;
- another OSF scene owns the actor;
- the helmet cannot be carried: an excluded fit, a profile veto, or a
  storage-case ground model. Unfitted standalone helmets animate without model correction.

An integrated suit is left to vanilla entirely. Any worn helmet, by biped slot 36
or a helmet keyword, that also carries `ArmorTypeSpacesuitBody` is one: the Starborn
suits, Apollo, both Heavy Miner Powered Rigs, the Monster Costume and the
Terran robot outfits. Its ground model is a storage case, so there is no helmet
to remove, carry or stow.

A player helmet is likewise left to vanilla while vanilla is not drawing the
spacesuit: none is worn, or `ActorShouldShowSpacesuit` hides it for a
settlement. Vanilla hides the helmet with the suit, so there is no worn state
to perform. Nothing is carried or stowed until the suit is drawn again.

Activating a load door holds an already pending removal through departure;
door fades also suspend automatic motion and its timeout. Keep the committed
helmet state until the destination is known, then reconsider its policy with
a fresh wait; a return outside cancels pending removal.

The existing manual-cycle protections (countermand, interruption cleanup, world
reset, failed-unseal refusal) remain the floor for every automatic path.

## Companions

Each active human follower uses independent protocol/runtime state and
their own environmental conditions. Exact ground/worn pairs qualify fitting;
nearby actors and crew are not enrolled by proximity. All enrolled actors retain their
own scenes, cosmetic ownership and cleanup. Shared automatic motions in the
same breathable cell are staggered by two seconds. See
[companion implementation](COMPANION_IMPLEMENTATION.md).

## First person

Standalone helmets use first-person removal and equip idles on
Starfield's stock graph. Removal commits when the hands take the
helmet. Equipping hides the hip copy at pickup and commits the worn helmet
when the rim passes the eyes. Switching to third person during the lift
returns the helmet to the hip. Switching after it seats leaves it on the head.
Both idles are baked from Suit Protocol's third-person Lin and hip clips onto
Starfield's first-person arms. The third-person preset supplies the fitted wrist
positions and finger curl. The first-person solver keeps those contacts relative
to the moving shell during the two-handed carry. A private animation object
draws the equipped ground model on the right wrist, so the rim can occlude the
gloves. The native plugin applies the item's material swaps and carried alignment.
The player retains control of the camera.
See the [motion and in-game checks](../test/game/first-person/README.md).

## Roadmap

Implemented: third-person head/hand/hip scenes, Automatic as the default,
19 measured model pairs, multi-follower parties, held dialogue, commitment,
airlock cycles and cockpit exposure handling.

Release gate:

1. **Fresh visual acceptance** of runtime fitting and natural movement/controller
   feel, including continuous motion through arrival/departure and interruption.
   A presentation mod's reputation is set by its worst observed frame, so this
   gate is about the absence of bad frames, not the presence of good ones.

After release:

2. The first-person audio/visor layer.
3. Broader helmet/body, ship/station and natural long-load coverage.
4. First-person arm animations for additional helmets.
5. Companion spatial audio, flashlight intent and demonstrated unsupported model cases.
6. A player-facing modded-helmet compatibility page that accepts profile
   submissions from other authors.

Positioning, naming and launch material are in [MARKETING.md](../packaging/nexus/MARKETING.md).

## Out of scope

Oxygen or hazard changes, suit stat changes, new UI beyond the OSF Settings page,
and any rule that disagrees with vanilla about whether a helmet is worn.
