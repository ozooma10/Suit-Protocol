# Suit Protocol marketing package

Updated 2026-12-09 for initial public release. This is positioning, not product.
The fantasy and pillars of record stay in [DESIGN.md](../../docs/DESIGN.md);
this page decides how the mod is named, described, shot, and shipped to players.

## The central problem

The design pillars are a good product brief and a hostile trailer brief.

> **Invisible by default.** After install there is nothing to configure and no key to press.

> **No gameplay stakes.** There is no time pressure, no exposure penalty, and no cost.

> **Moments over frequency.** The fantasy lands in a few recurring beats. Everything else should stay quiet.

That is the correct design. It is also hard to film if you pitch it as a system.
You cannot shoot "you never have to think about it," and a mod page whose
headline promise is the absence of friction gives a browsing player nothing to
want.

The resolution is a split, and every decision below follows from it:

- **The product stays invisible.** Do not add stakes, timers, prompts, or UI to
  make the mod easier to sell. The quiet is the moat.
- **The marketing sells the moments.** Concrete, grounded images—first-person
  hands lifting the shell, the metallic clip onto the belt carabiner with
  weighty stride sway, your crew staggering off their helmets behind you, a
  quiet dialogue holding your helmet under your arm—rather than a wall of
  mechanics.

## The fantasy, restated for players

The design doc's version is accurate and unromantic:

> Your character, and the people around you, handle their helmets the way real
> astronauts would, and you never have to think about it.

The player-facing fantasy is not realism. Realism is the mechanism. The fantasy
has four layers, in order of selling power:

**1. Competence.** The mod's real subject is a person who has done this a
thousand times. Unclip from the belt carabiner, lift, seat, keep walking—in
third person or first person. Nobody freezes, nobody stands at attention,
nothing teleports into existence. The register is *For All Mankind* and *The
Expanse*: professionals in their element. Vanilla's instant swap makes your
character look like an avatar wearing equipment; this makes them look like
someone who works here.

**2. Tactile presence.** When the helmet comes off, it does not vanish into
hammerspace. It swings onto a grounded EVA belt carabiner with real pendulum
weight as you walk, tucks neatly to the hip if you prefer, or rests naturally
under your arm while you stroll or talk. In first person, your own hands grip
your actual equipped helmet—matching its mesh and finish—while you keep walking,
sneaking, and looking around.

**3. Threshold.** The helmet going on is the moment the world turns hostile.
Vanilla erases that moment—the seal costs nothing, so the airlock means nothing.
Restoring the motion restores the threshold, and a planet you have to *prepare*
to walk onto is a different planet.

**4. Crew.** Your followers—Sarah, Barrett, Sam, Andreja, or a full multi-follower
party via *The Gang's All Here*—take their helmets off a beat after you do, clip
them to their belts, and stand there holding them while they talk to you. One
actor handling their own gear is a nice animation; a whole crew doing it with a
natural beat between them is a scene, turning followers into colleagues.

## Goals

1. Make a player notice an immersion break they had stopped seeing—and then be
   unable to unsee it.
2. Make arrival, airlocks, and departure feel like events rather than loading
   boundaries, in both first person and third person.
3. Make every active follower read as crew.
4. Cost the player nothing: zero plugins (`.esm`/`.esp`), no stats or oxygen
   touched, no menus required out of the box, and no risk of the mod looking
   broken in front of them.

Goal 4 is also the main *objection handler*, and it belongs above the fold on
every surface. Starfield players have been burned by cosmetic mods that quietly
changed suit behaviour or needed fragile ESP patches. "Pluginless. Your real
helmet stays equipped; oxygen, hazards, and stats are untouched by construction"
belongs in the first paragraph of the mod page and on screen in the trailer.

## What the player should feel, in sequence

| Moment | Target feeling | Failure mode |
|---|---|---|
| Watching the trailer | Recognition, then irritation at vanilla — *"oh no, it really does just pop on"* | "Neat animation demo" — admiring the craft instead of resenting its absence |
| Install | Nothing. Pluginless, no prompt, no key required | Being asked to configure a dozen sliders before playing |
| ~30 minutes in | A double-take. *"Wait, did Sarah just clip her helmet to her belt?"* | Noticing jank before the mod has earned trust |
| Ongoing | Quiet pride in the character; the urge to enter Photo Mode | Watching for bugs instead of living in the world |
| Ever | — | "That clipped badly" / "I have to micromanage this now" |

The screenshot urge in row four is not a nicety. Presentation mods spread
through other people's screenshots, which is why the **belt carabiner**, the
**under-arm Carry toggle**, the **dialogue hold**, and **Photo Mode pose freeze**
are commercially the most valuable persistent features in the project: they stay
visible in every screenshot a player takes for some other reason.

## Naming

**Keep Suit Protocol as the brand, and pair it with a clear subtitle.**

> **Suit Protocol — Animated Helmets**

Taglines, in order of preference:

1. **"Starfield decides when. Suit Protocol shows how."** — the honest promise,
   and it pre-empts the "does this change gameplay" question in seven words.
2. "Your helmet comes off into your hand. Automatically."
3. "No more teleporting helmets."

One-line short description for the mod page:

> Take off your helmet into your hand, clip it to a physics belt carabiner, and
> seal up before stepping into vacuum—in third person and first person, for you
> and all active followers, with zero plugins and zero changes to suit stats.

## Launch differentiators & scope discipline

### Shipped for initial release (highlight these)

- **Third person & first person out of the box** — full 1P equip/remove with
  live per-helmet hand grips, material swaps, retimed sounds, free movement/look,
  and mid-motion cancel/reversal (no extra ESM).
- **Grounded EVA belt carabiner with physics** — default **Belt clip** stow
  probing each suit's belt footprint (no floating), 2-link carabiner strap,
  single-arc drop/unclip, 1g gravity catch, weighty stride sway, and layered
  latch foley—plus **Tucked** and **Hidden** options.
- **All active human followers** — works across single companions and
  multi-follower parties (*The Gang's All Here*), with independent environmental
  checks, natural stagger, mirrored manual toggles, and coordinated Lin/Heller
  equip variety.
- **Carry helmet, Dialogue hold & Photo Mode freeze** — toggle continuous
  under-arm carry while walking or talking, hold naturally through dialogue, and
  freeze active 3P motions and carried poses in Photo Mode.
- **Deep helmet support & fitted grips** — 28 reviewed vanilla/DLC fits
  (covering 49+ base-game armors including Mark I), 57 per-mesh hand-grip
  presets with grounded wrist/finger locking (3P & 1P), automatic runtime
  centering/sizing/bulky-hip clearance for unmatched modded standalone helmets,
  and optional **Helmet Studio** for mod authors.
- **Five clean settings, zero plugins** — Automatic works immediately; no ESP/ESM,
  no material INI tweaks required.

### Explicitly do not add (and never imply in marketing)

- Any oxygen, exposure, timer, or survival penalty interaction. The absence of
  stakes is the product.
- Any post-produced visor overlay, audio muffle, breath sound, or camera dip in
  the trailer that the mod does not actually ship.

### Post-launch opportunities (do not promise in launch trailer)

- Optional first-person visor/acoustic-muffle layer.
- Community-submitted Helmet Studio profile hub for popular modded armors.

## Trailer — Cinematic Showcase (~85–90s)

**Format:** 16:9 (1440p or 1080p, 60 fps), ~85–90 seconds including a crisp
Vanilla vs. Suit Protocol A/B coda. **No voiceover.** Minimal, restrained
aerospace-style lower-third feature callouts (2 short lines, unobtrusive bottom-left)
so every key capability lands at a glance without breaking the *For All Mankind*
cinematic tone.

The before/after comparison stays at the **end**, not the start: opening on
vanilla makes it a technical demo; opening on the seal hooks the viewer in five
seconds, the body sells the feeling and breadth, and the coda closes the skeptic.

The dramatic order is **Seal → Vacuum → First Person → Home & Carabiner → Crew →
Living Moments → Variety → Clean Setup → Title → Vanilla A/B Coda**.

### Visual & audio identity

- **Typography & palette** (matching `nexus-page.html`):
  - Dark background cards: `#181a19`
  - Primary ink: `#edeae2` (`Bahnschrift` tracked uppercase for labels/titles)
  - Accent rule / highlight: `#f4bf81` (warm Constellation amber)
  - Secondary copy: `#b6b6ab` (`Segoe UI` / `Segoe UI Semilight`)
- **Lower-third callouts:** Appear ~0.5 s after a cut, stay 2.5–3.5 s, fade out
  cleanly before the next cut. Never cover the character's hands, face, or hip.
- **Music:** Understated, modern hard-sci-fi ambient/pulse bed (sparse low synth,
  gentle rhythmic pulse from Beat 5 onward, no bombastic orchestral trailer horns).
  In-game music is muted during capture so all authentic mod foley mixes cleanly
  above the music bed—with a **complete 1.5-second music drop** on Beat 4.

### Beat-by-beat storyboard

| Beat | Time | Duration | Visual | Audio | On-screen callout |
|---|---|---|---|---|---|
| **1. Cold Open: The Seal** | 0:00–0:07 | 7 s | Black → warm Cydonia interior or Luna airlock. 3P three-quarter shot: player walks steadily toward the exit without breaking stride, unclips helmet from belt carabiner in one fluid arc, lifts two-handed, seats helmet (hair fades cleanly). Hard cut on seal clunk. | Room tone only (no music). Carabiner unclip + authentic Lin/Heller seal clunk loud and crisp in the clear. | *(None — pure hook)* |
| **2. Threshold & Airlock** | 0:07–0:14 | 7 s | Airlock cycles outward / Mars doorway opens into stark red exterior light. Wide shot stepping out onto Mars/Luna surface, sealed silhouette against harsh vacuum. | Interior hum gives way to thin exterior wind / lunar silence. Low sustained synth note enters gently. | **AUTOMATIC**<br>*Starfield decides when. Suit Protocol shows how.* |
| **3. First-Person Immersion** | 0:14–0:26 | 12 s | Two unbroken 1P cuts: **(3a)** Stepping indoors, player keeps walking and looking around while hands lift their equipped helmet cleanly off and down to the hip (~4.5 s); **(3b)** Contrasting doorway/exterior beat lifting the helmet back on over the eyes with smooth alpha fade (~5.5 s). | Retimed 1P removal/stow foley and Lin equip audio clear above light music pulse. | **FIRST & THIRD PERSON**<br>*Walk, sneak, look around — cancel or reverse anytime* |
| **4. Home & Belt Carabiner** *(Peak)* | 0:26–0:38 | 12 s | Stepping back inside Cydonia (`002DC7E0`), 3P rear-right three-quarter angle framing both hands and the right hip. Unbroken walk: helmet lifts off, hair fades in, right hand clips it onto the EVA belt carabiner — visible metallic latch, crisp 1g gravity drop-catch, and natural weighty pendulum sway as the character walks on. | **Drop music completely for 1.5 s** across helmet release and metallic carabiner latch; let the foley land in silence, then gently bring the bed back as the walk continues. | **BELT-CARABINER PHYSICS**<br>*Suit-probed clip · Pendulum sway · Tucked & Hidden options* |
| **5. Crew: Active Followers** | 0:38–0:50 | 12 s | Inside Cydonia or ship bay with active human followers (Sarah + multi-follower party via *The Gang's All Here* if available, or Sarah + crew). Right after the player unseals, followers stagger naturally (~2 s delay), lift off their distinct helmets (or seal with coordinated Lin/Heller variety), clip them to their belts, and stride forward as a crew. | Spatial actor audio — followers' removal and carabiner clicks layered in the room. Music pulse settles into a warm groove. | **ALL ACTIVE FOLLOWERS**<br>*Independent conditions · Natural stagger · Multi-follower ready* |
| **6. Carry · Dialogue · Photo Mode** | 0:50–1:02 | 12 s | Three cohesive ~4 s beats: **(6a)** Toggling **Carry helmet** to hold the helmet under the arm while strolling through New Atlantis / Lodge; **(6b)** **Hero thumbnail beat:** Dialogue two-shot with Sarah in the Lodge, helmet held naturally under the arm while talking (Sarah's helmet on hip or held); **(6c)** Mid-motion or held pose snapping cleanly into Photo Mode with the pose frozen in place. | Warm understated lift; clean ambient room tone on dialogue beat. | **CARRY · DIALOGUE · PHOTO MODE**<br>*Hold under your arm anytime · Freeze active poses in Photo Mode* |
| **7. Helmet Variety & Fitted Grips** | 1:02–1:12 | 10 s | 3–4 crisp, unbroken ~2.5–3 s clips showcasing distinct shells with grounded finger/wrist grips and clean belt stows across male & female bodies: e.g. Cydonia variant (material swap), Mark I or Deep Recon, UC Tactical Agility / Pirate Sniper, plus an unmatched/modded standalone helmet. | Rhythmic pulse building softly; crisp contact foley accents on each beat. | **57 HAND-GRIP PRESETS**<br>*Vanilla, DLC & automatic modded standalone helmet support* |
| **8. Clean Settings & Final Seal** | 1:12–1:18 | 6 s | **(8a)** Brief 2.5 s crisp view of **OSF Settings → Suit Protocol → General** showing all 5 clean controls (quick highlight of Belt clip / Tucked / Hidden); **(8b)** Final 3.5 s confident seal-up into airlock light, cutting sharply to black on the clunk. | Music swells gently, then cuts dead on the final helmet seal clunk. | **FIVE SETTINGS · ZERO PLUGINS**<br>*No .esm/.esp · Real helmet stays equipped* |
| **9. Title Card** | 1:18–1:24 | 6 s | Dark slate card (`#181a19`): **SUIT PROTOCOL** / *Animated Helmets for Starfield* / *Third-Person · First-Person · Followers · Belt Physics*. Beat pause, then solo bottom line: *Your suit stats and oxygen never change.* | Low resonant tail fading into near-silence. | *(Full-screen Title Card)* |
| **10. Vanilla A/B Coda & End Card** | 1:24–1:33 | 9 s | Exact same Cydonia doorway, identical camera & FOV: **VANILLA** (~2 s — helmet teleports instantly and silently; hold half a beat too long) → **SUIT PROTOCOL** (~4 s — smooth belt unclip, lift, and seal clunk) → **End Card** (~3 s — requirements + *Pluginless · Steam PC 1.16.244.0*). | Total silence on Vanilla pop; full authentic unclip + seal on Suit Protocol; quiet end fade. | `VANILLA` / `SUIT PROTOCOL` corner badges + Requirements End Card |

*(Target runtime: **1:30–1:33**. If a tighter ~75 s cut is desired during assembly, trim 1–2 s each from Beats 2, 3, 6, and 7 without cutting inside any animation.)*

### Craft rules

- **Never cut inside an animation.** Every removal, equip, carry transition, and
  carabiner clip plays cleanly from start to finish in one unbroken shot. The
  product claim is "this does not look janky"; cutting mid-motion reads as hiding
  clipping. This rule outranks every other note.
- **No slow motion, no speed ramps, no manic orbiting camera.** Keep camera motion
  calm—either walking naturally with the player or gently tracking/locked—so it
  reads as lived-in gameplay, not a tech reel.
- **The sound is the mod.** Capture with in-game music at 0 and effects at 100%.
  Mix the authentic shipped Lin/Heller equip sounds, removal foley, and carabiner
  latches above the music bed, and leave true silence around the Beat 4 peak.
- **One clean take per beat.** A take with a glove clip, hair poke-through, failed
  fallback swap, or vanity-camera drift gets reshot, not disguised in the edit.
- **Mix nothing the mod does not ship.** No fake visor overlay, no fake helmet
  muffle, no fake breathing audio, and no post-production camera dip. Everything
  heard is Starfield + Suit Protocol's shipped audio + an obvious music bed.
- **HUD off (`tm`) for gameplay beats** (except Beat 6c Photo Mode UI framing if
  desired, and Beat 8a showing the clean 5-control OSF Settings menu). Consistent
  time of day and clean framing.

### Gate

Capture runs on the rebuilt production release build (`suit_test_hooks=false`)
with the published OSF Animation 2.0.0+ (`OSF_RegisterClipPoseV1`) and OSF
Settings 1.2.0+ dependencies. Because the no-cut rule exposes every single frame
of motion, shooting the trailer doubles as final visual acceptance for 3P/1P
grips, belt-carabiner physics, hair fade, and multi-follower staggering. Fix any
visual issue discovered on set rather than cutting around it.

## Mod page

**Title:** Suit Protocol — Animated Helmets

**Gallery order:**

1. **Trailer** (YouTube link to the ~90 s Cinematic Showcase above).
2. **Hero image:** Dialogue two-shot — player and Sarah in the Lodge, helmet held
   under the arm.
3. **Belt carabiner close-up:** Helmet clipped to the EVA belt carabiner while
   walking through Cydonia / New Atlantis.
4. **First-person lift:** Hands gripping a fitted helmet mid-lift in first person.
5. **Crew moment:** Multiple followers removing/stowing helmets together inside
   Cydonia.
6. **Settings page:** OSF Settings → Suit Protocol → General (5 controls, one
   group — showing how lightweight and pluginless the setup is).

**Description order:**

1. The feeling in two vivid sentences (no mechanics).
2. Above-the-fold facts: **Third-person & first-person**, **all active human
   followers**, **pluginless (no ESM)**, and **real helmet stays equipped
   (stats/oxygen/hazards untouched)**.
3. Key features in crisp scannable bullets (Automatic & airlocks, Belt-carabiner
   physics / Tucked / Hidden, 1P free-movement animations, Multi-follower crew,
   Carry / Dialogue / Photo Mode freeze, 57 hand-grip presets + automatic modded
   standalone helmet support).
4. Requirements & installation (Starfield 1.16.244.0 Steam, SFSE, Address
   Library, OSF Animation 2.0.0+, OSF Settings 1.2.0+).
5. Supported helmets & Helmet Studio note for mod authors.
6. Known limits stated plainly (integrated suits & hidden settlement spacesuits
   use vanilla visibility).
7. Credits, license, and disclosure.
