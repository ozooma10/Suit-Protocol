# Suit Protocol marketing package

Drafted 2026-10-22. This is positioning, not product. The fantasy and pillars of
record stay in [DESIGN.md](../../docs/DESIGN.md); this page decides how the mod is named,
described, shot and shipped to players, and names the product changes that would
raise the ceiling on all three.

## The central problem

The design pillars are a good product brief and a hostile trailer brief.

> **Invisible by default.** After install there is nothing to configure and no key to press.

> **No gameplay stakes.** There is no time pressure, no exposure penalty, and no cost.

> **Moments over frequency.** The fantasy lands in a few recurring beats. Everything else should stay quiet.

That is the correct design. It is also unfilmable. You cannot shoot "you never
have to think about it," and a mod page whose headline promise is the absence of
friction gives a browsing player nothing to want.

The resolution is a split, and every decision below follows from it:

- **The product stays invisible.** Do not add stakes, timers, prompts or UI to
  make the mod easier to sell. The quiet is the moat.
- **The marketing sells the moments.** Five or six specific images, not the
  system that produces them. DESIGN.md's "beats" section is already the
  storyboard; it just needs to be treated as marketing copy rather than scope.

## The fantasy, restated for players

The design doc's version is accurate and unromantic:

> Your character, and the people around you, handle their helmets the way real
> astronauts would, and you never have to think about it.

The player-facing fantasy is not realism. Realism is the mechanism. The fantasy
has three layers, in order of selling power:

**1. Competence.** The mod's real subject is a person who has done this a
thousand times. One hand to the hip, lift, seat, keep walking. Nobody stops,
nobody stands at attention, nothing blinks into existence. The register is *For
All Mankind* and *The Expanse*: professionals in their element. Vanilla's instant
swap makes your character look like an avatar wearing equipment; this makes them
look like someone who works here. Competence is the most reliably pleasurable
thing a presentation mod can sell, because the player gets the credit for it.

**2. Threshold.** The helmet going on is the moment the world turns hostile.
Vanilla erases that moment — the seal costs nothing, so the door means nothing.
Restoring the motion restores the threshold, and a planet you have to *prepare*
to walk onto is a different planet. This is why airlock and sit-down mods land
far above their apparent weight class.

**3. Crew.** Sarah takes her helmet off two seconds after you do, and then stands
there holding it while she talks to you. The project documents this as a feature
row. It is the strongest thing in the mod. One actor handling their own gear is a
nice animation; two actors doing it with a beat between them is a scene, and it
converts companions from followers into colleagues. **This should be the key
image of the entire campaign.**

## Goals

1. Make a player notice an immersion break they had stopped seeing — and then be
   unable to unsee it.
2. Make arrival and departure feel like events rather than loading boundaries.
3. Make the active companion read as crew.
4. Cost the player nothing: no stats touched, no settings to learn, no risk of
   the mod looking broken in front of them.

Goal 4 is also the main *objection handler*, and it belongs above the fold on
every surface. Starfield players have been burned by cosmetic mods that quietly
changed suit behaviour. "Your real helmet stays equipped; oxygen, hazards and
stats are untouched by construction" needs to be in the first paragraph of the
mod page and on a card in the trailer.

## What the player should feel, in sequence

| Moment | Target feeling | Failure mode |
|---|---|---|
| Watching the trailer | Recognition, then irritation at vanilla — *"oh no, it really does just pop on"* | "Neat animation" — admiring the craft instead of resenting its absence |
| Install | Nothing. No prompt, no menu, no key to bind | Being asked to configure anything |
| ~30 minutes in | A double-take. *"Wait, did she just take her helmet off?"* | Noticing the mod before it has earned it |
| Ongoing | Quiet pride in the character; the urge to screenshot | Watching for the animation instead of living in it |
| Ever | — | "That looked janky" / "I have to manage this now" |

The screenshot urge in row four is not a nicety. Presentation mods spread
through other people's screenshots, which is why the hip helmet and the
helmet-in-hand dialogue pose are commercially the most valuable features in the
project: they are *permanently visible state*, not a two-second animation, so
they appear in every shot a player takes for some other reason.

## Naming

**Recommendation: keep Suit Protocol as the brand, and never ship it naked.**

The name works as a brand — short, clean, sounds like a system, memorable, and it
already carries thirteen prototype releases and the whole native/scene namespace.
It fails as a *label*, in two specific ways:

- It does not contain the word "helmet," so it does not surface for the search a
  prospective user actually types.
- "Suit" and "Protocol" both read as *systems* vocabulary. A player scanning a
  mod list reads it as an oxygen or hazard overhaul. That mis-sorts the audience
  in both directions: survival players click and bounce, animation players never
  click. The name is currently working against the mod.

A subtitle fixes a label without costing a brand:

> **Suit Protocol — Animated Helmets**

Taglines, in order of preference:

1. **"Starfield decides when. Suit Protocol shows how."** — the honest promise,
   and it pre-empts the "does this change gameplay" question in seven words.
2. "Your helmet comes off into your hand. Automatically."
3. "No more teleporting helmets."

One-line short description for the mod page:

> Your helmet comes off into your hand, rests on your hip, and goes back on when
> the air runs out — automatically, with no change to your suit, oxygen or stats.

If a rename is genuinely on the table, the strongest pure-marketing option is
**Helmets Off**: plain English, instantly legible, warm, and it says exactly what
it does. I would not take it. The discoverability gain is real but small next to
losing an established identity, and the subtitle recovers most of it.

## Product changes that would raise the ceiling

Marketing changes move the conversion rate. These move the audience size. Each is
listed against the pillars it has to respect. Items 1–4 apply to the initial,
third-person-only release; item 5 is the largest lever available afterwards.

### 1. Treat the hip helmet and the dialogue pose as the headline features.

Both already work and both are already on by default. Neither is marketed. They
are the mod's only *persistent* visual state and therefore the only parts that
appear in screenshots a player didn't set out to take. Promote them from
mechanism to selling point: the hip helmet is a silhouette change, and the
dialogue pose is the key art.

### 2. Hold the helmet through photo mode.

**Hold helmet briefly** is an unbound gesture whose dwell expires on a timer. If
entering photo mode froze an active hold instead of letting it lapse, the mod
would feed the exact loop that distributes presentation mods. Worth checking for
feasibility; cheap if the hook exists.

### 3. Make modded-helmet compatibility a public, open page.

19 measured pairs across 49 base-game records is strong coverage of vanilla, and
the Starfield armour scene runs on custom suits. "Does it work with *X* suit?"
will be the busiest thread on the page from week one. A visible compatibility
list plus a documented way for other authors to ship a profile entry turns that
thread into inbound links from their mod pages.
[MODDED_HELMETS.md](../../docs/MODDED_HELMETS.md) is most of this already; it needs to
become a player-facing page that invites submissions, not an internal note.

### 4. Say loudly what is not supported.

Third person only, unmeasured female meshes, approximate fits, Mark I. State the
camera first and state it in the first screen of the mod page: the mod has no
first-person presentation, so a player who never leaves the default camera sees
nothing.

Naming limits above the fold buys disproportionate goodwill and kills most of the
bug queue. A presentation mod's reputation is set by its worst observed frame, so
pre-describing the worst frame is free insurance.

### 5. After launch: the first-person layer. The largest remaining lever.

Deferred from the initial release by decision, and worth returning to first.

Most Starfield players play in first person, so while the mod is third-person
only its reach is capped at players who already run that camera or who take
screenshots. That cap is the difference between a mod screenshot-takers love and
a mod *everybody feels*, plausibly an order of magnitude.

DESIGN.md scopes the cheap version, which needs no animation and no first-person
skeleton support:

- seal and release sounds;
- a short audio muffle while sealed, lifted on removal;
- a faint visor frame or breath fog fading in on seal and out on release;
- a small camera dip during the motion.

That package is, by itself, a complete and marketable mod for the first-person
player, and a far better second release than more helmet coverage. The muffle is
the part people write comments about: it makes the inside of the helmet a
different acoustic space, so the threshold fantasy lands without a single visible
arm. It would also give a future trailer its first first-person shot.

### Explicitly do not add

Any oxygen, exposure, timer or penalty interaction. It breaks the no-stakes
pillar, moves the mod into a crowded category where it would compete with
survival overhauls on their terms, and — worst — turns every deferred animation
from a cosmetic shrug into a gameplay bug. The absence of stakes is the product.

## Trailer

About 60 seconds plus a 6-second coda. No voiceover. No text until the title
card. The session that shoots it — locations, saves, console and camera setup,
and a take-by-take checklist — is in
[trailer capture](TRAILER_CAPTURE.md).

A narrated trailer contradicts the thing being sold; if the mod needs explaining,
it has failed. The before/after comparison goes at the **end**, not the start:
opening on vanilla makes it a feature video, and a feature video sells to people
who are already convinced. The body sells the feeling; the coda closes the
skeptic.

The dramatic order is deliberately *not* DESIGN.md's frequency order. Out,
hostile, home, human.

### Shot list

**0:00–0:05 — The seal.** Black, then room tone. Third person, tight on the
shoulders, warm hab interior. The character walks toward the airlock and, without
breaking stride, sweeps the right hand to the hip, lifts, seats the helmet.
Hiss-clunk. Hard cut to black on the clunk. Five seconds, no words, and the
audience already knows what the mod is.

**0:05–0:12 — Out.** The airlock cycles. Light turns from warm interior to hard
exterior white. Wide: the character steps onto bare ground. The audio world flips
to the game's own exterior bed — wind, or the thin dead quiet of an airless
moon. Music enters on one low sustained note.

**0:13–0:22 — Vacuum.** Two or three short shots working or walking outside,
sealed. Purpose is contrast only: out here the helmet is always on. Keep it
brief; this is the trough.

**0:23–0:33 — Home.** Approach a habitat door, interior. The character keeps
walking and the helmet comes off into the hand one-handed, stride unbroken. The
exterior bed gives way to interior room tone, and the release sound lands in the
clear — **drop the music entirely for one full second here.** This is the
emotional peak of the piece and it is carried by sound, not picture. Then the
helmet drops to the hip.

**0:34–0:44 — Human.** Sarah is in the room, her own helmet under her arm.
Dialogue camera. They talk. Hold it. Two people in a room holding their helmets,
no text, no music swell. This is the thumbnail, and the screenshot that gets
reposted.

**0:45–0:50 — Signature.** Three quick beauty shots: the helmet on the hip in a
New Atlantis crowd; the character at a console, helmet still held; a photo-mode
hold. Music builds.

**0:51–0:56 — Title.** Hard cut to black on a final seal. **SUIT PROTOCOL** /
*Animated helmets. Automatic.* Then one line, alone: *Your suit stats never
change.* That card answers most of the comment section before it exists.

**0:57–1:03 — Coda.** A/B, two seconds each, played twice. VANILLA: the helmet
pops on, silent, instant — hold a half-beat too long on it. SUIT PROTOCOL: the
motion. Then the requirements card (SFSE, OSF Animation, OSF Settings) and the
URL.

### Craft rules

- **Never cut inside an animation.** Every motion plays start to finish in one
  unbroken shot. The entire product claim is "this does not look janky"; a cut
  mid-motion reads as concealment. This rule outranks every other note here.
- **No slow motion, no speed ramps, no orbiting camera.** All three read as an
  animation showcase, which undercuts the ordinary-competence register. The
  camera stays still or walks with the character.
- **The sound is the mod.** Mix the seal and release above everything else, and
  put silence around them — a sound with nothing underneath it feels physical.
- **One take per beat.** A take with a clip, a pop or a bad hair frame gets
  reshot, not fixed in the edit.
- **Mix nothing the mod does not ship.** The mod has no first-person audio or
  visor layer, so the edit must not add a helmet muffle, a visor overlay, breath
  or a camera dip in post. Everything on the soundtrack is either the game's own
  audio or music that is unmistakably music. A trailer effect that a player
  cannot reproduce after installing reads as a bait, and it is the fastest way to
  lose the goodwill the "it doesn't touch your stats" card buys.
- **Third person only, and say so on the card.** Not buried in the description —
  on screen, in the requirements card at the end: *Third-person presentation.
  First person not yet supported.*
- HUD off, consistent time of day, letterbox. Cheap cohesion.

### Gate

The trailer cannot be shot before the pending in-game visual acceptance passes.
[IMPLEMENTATION_STATUS.md](../../docs/IMPLEMENTATION_STATUS.md) still lists rear-view
clearance, the current hip placement candidate and all-angle hair clearance
during the transition as unverified in game, and the no-cut rule above means a
single bad frame costs a whole beat. Shooting the trailer *is* the harshest
available acceptance test; expect the shoot itself to surface fit problems, and
budget for that rather than treating capture as a post-release task.

## Mod page

**Title:** Suit Protocol — Animated Helmets

**Images, in order:**

1. The dialogue two-shot — player and Sarah, helmets held. (Hero.)
2. Mid-removal, helmet in hand, walking.
3. Helmet on the hip, in a crowd, from behind.
4. Sealing at an airlock door, exterior light on the visor.
5. The settings page. Five controls, one group — shown deliberately, because
   "this is all there is" is itself the pitch.

**Description order:**

1. The feeling, in two sentences. No mechanism.
2. Two facts, both above the fold: it does not change your suit, oxygen, hazards
   or stats; and it is third-person only, with first person not yet supported.
3. The beats — arrival, dialogue, the hip, departure — as four short lines.
4. Companions.
5. Requirements and versions.
6. Supported helmets, with a link to the compatibility page and an invitation.
7. Known limits, stated plainly.
8. Credits, licence, third-party terms.

Install instructions go last, or on a second tab. A player deciding whether they
want this does not need MO2 steps, and the current README's ordering — settings
and mechanism before fantasy — is the wrong shape for a page whose job is to make
someone want the mod. Keep the README as it is for developers; the mod page is a
different document with a different reader.
