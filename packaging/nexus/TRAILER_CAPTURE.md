# Trailer capture session plan

Updated 2026-12-09. Turns the 10-beat (~90 s) Cinematic Showcase storyboard in
[MARKETING.md](MARKETING.md) into a single repeatable capture session whose raw
clips drop straight into `trailer/raw/` for automated assembly via
`trailer/assemble_trailer.py`.

Read this alongside [ACCEPTANCE.md](../../docs/ACCEPTANCE.md). Because the
trailer enforces a strict **no-cut-inside-motion** rule across third person,
first person, belt-carabiner physics, and multi-follower parties, shooting it
doubles as the final visual acceptance pass before initial public release.

## Do not use the test harness for this

The scenario runners in [test/game](../../test/game/README.md) capture periodic
stills via the console mailbox rather than continuous 60 fps gameplay video.
Shoot everything below in a normal play session with OBS or ShadowPlay running.

## Before the session

### 1. Build, verify, and deploy the production payload

With Starfield closed:

```powershell
xmake build -y "Suit Protocol"
xmake build -y suit-protocol-test && xmake run suit-protocol-test
xmake build -y suit-protocol-fit-check && xmake run suit-protocol-fit-check dist\SFSE\Plugins\SuitProtocol\HelmetFits\60-vanilla-reviewed.json
xmake build -y suit-protocol-grip-check && xmake run suit-protocol-grip-check dist\SFSE\Plugins\SuitProtocol\grip-library.json
xmake run suit-protocol-grip-check dist\SFSE\Plugins\SuitProtocol\grip-library.json --first-person
xmake build -y suit-protocol-deploy
```

Use your normal release MO2 profile (not any test-hook or candidate helper
profile), with published **OSF Animation 2.0.0+** (`OSF_RegisterClipPoseV1`) and
**OSF Settings 1.2.0+**.

### 2. Settings (`OSF Settings → Suit Protocol → General`)

| Control | Setting for shoot | Notes |
|---|---|---|
| **Helmet mode** | `Automatic` (Beats 1–2, 3a, 4, 5, 10b) · `Manual` (Beats 3b, 6, 7, 8b) | Switch cleanly between Automatic and Manual groups; Automatic is the shipped default |
| **Companion helmets** | `On` | Required for Beats 5 and 6b (works with 1 follower or a multi-follower party via *The Gang's All Here*) |
| **Stowed helmet** | `Belt clip` (default) | Showcases the grounded EVA carabiner & pendulum physics; briefly highlight `Tucked` / `Hidden` in Beat 8a |
| **Toggle helmet** | Bind temporarily (e.g., `H`) | Unbound by default; needed for Manual beats and controlled reversals |
| **Carry helmet** | Bind temporarily (e.g., `J`) | Unbound by default; needed for Beat 6a/6b/6c |

Keep Starfield's vanilla **Hide Spacesuit Helmet in Breathable Areas** enabled
for all Automatic beats (and make sure **Hide Spacesuit in Settlements** is
**OFF** whenever shooting in New Atlantis or Cydonia, since Suit Protocol
intentionally defers to vanilla when Starfield hides the entire spacesuit).

### 3. Graphics, audio, and recorder

- **Graphics:** Highest stable 60 fps preset at native 1440p or 1080p (keep the
  exact same resolution and framerate across every take).
  - **Motion blur:** OFF (prevents smearing the helmet rim mid-arc).
  - **Depth of field & Film grain:** OFF.
  - **Dynamic resolution & Frame generation:** OFF.
- **In-game Audio:**
  - **Music:** `0%` (critical—so the assembly script mixes the ambient music bed
    independently and drops it cleanly to silence on Beat 4).
  - **Master / Effects / Dialogue / Footsteps:** `100%`. All shipped Lin/Heller
    equip events, 1P/3P removal foley, and carabiner latch audio record directly
    from the game—no fake sound replacement needed.
- **Recorder (OBS / ShadowPlay):** 1440p or 1080p, **60 fps**, NVENC
  **45–60 Mbps**, MP4 (or MKV remuxed to MP4), system audio only, mic muted.
  Roll at least **2 seconds before** each motion starts and keep rolling
  **2 seconds after** it finishes settling.

## Camera and HUD setup

Prevent Starfield's idle vanity camera from orbiting mid-take:

```text
cgf "Utility.SetINIBool" "bDisableAutoVanityMode:Camera" true
```

Useful console controls:

- `tm` — toggle HUD completely off for gameplay beats (turn back on briefly for
  Beat 8a OSF Settings menu and Beat 6c if showing the Photo Mode frame).
- `fov 70` (or your preferred focal length—record it and reuse the exact value
  for the Vanilla A/B coda).
- `tfc` — unfrozen free camera for beauty/framing angles. **Never use `tfc 1`**
  (it freezes gameplay and stops animations).
- `sucsm 3` — slower, cinematic free-camera speed when framing Beat 6a/6b.
- `tdetect` / `tcai` — optional on crowd shots (Beat 6a/7); keep **OFF** for
  Beat 5 (followers walking) and Beat 6b (Lodge dialogue).
- Diagnostics (close console immediately after so queued gameplay runs):
  ```text
  cgf "SuitProtocolNative.DebugDumpHelmet"
  cgf "SuitProtocolNative.DebugDumpProtocol"
  cgf "SuitProtocolNative.DebugDumpCompanion"
  ```

## On-set discipline

Suit Protocol intentionally defers motion in busy states. While rolling:

- **Holster your weapon** (a drawn weapon blocks removal/equip).
- **Walk smoothly** (no sprinting, jumping, jetpacking, or swimming).
- Stay out of combat (4 s post-combat calm), menus, furniture, and console.
- Respect built-in timings:
  - **2.0 s settle** after an animated change before Automatic reverses it.
  - **2.0 s companion stagger** on shared breathable automatic motions (0.35–0.9 s
    variable delay on mirrored manual toggles).
  - **0.25 s transition cooldown** between rapid manual toggles.
  - **5.0 s animation wait** before Automatic falls back to vanilla instant swap
    (always verify the real animation played, not the fallback).

## Automated per-clip setup (`bat sp_*`)

Instead of manually teleporting, switching modes, and equipping suits between
takes, run `python trailer/setup_shoot.py` to install 30 live console batch
scripts into the Starfield game root (works even while Starfield is already
running; remove afterward with `python trailer/setup_shoot.py --remove`).

Open the console (`~`), type `bat <name>`, close the console, and roll:

| Command | Prepares |
|---|---|
| `bat sp_prep` | Session baseline: `fov 70`, disable vanity orbit, vanilla helmet hide ON, settlement suit visible, Belt clip, Companions ON, Constellation set |
| `bat sp_01` | **Beat 1 / 8b:** Cydonia interior, Manual, Belt clip, 3P (then run `bat sp_stow` to start on hip) |
| `bat sp_02` | **Beat 2:** Mars exterior daylight, Automatic, 3P |
| `bat sp_03a` / `bat sp_03b` | **Beat 3a / 3b:** 1P Cydonia return (Automatic) / 1P equip (Manual, then `bat sp_stow`) |
| `bat sp_04` | **Beat 4 (Peak):** Mars exterior at Cydonia entry, Automatic, Belt clip, 3P |
| `bat sp_05` | **Beat 5 (Crew):** Mars exterior at Cydonia entry, Automatic (after load run `bat sp_crew` or `bat sp_crew2`) |
| `bat sp_06` / `bat sp_06a` | **Beat 6:** The Lodge interior / New Atlantis Lodge plaza, Manual, Belt clip (run `bat sp_crew` after load for Sarah) |
| `bat sp_07a` / `sp_07b` / `sp_07c` | **Beat 7 (Variety):** Swap in-place to Power Assist Armor / Ryujin Stealth / UC Tactical Agility (SFBGS050 sets not seen in other beats), pre-sealed for toggle |
| `bat sp_08a` | **Beat 8a:** The Lodge warm backdrop, Automatic, ready to open Mod Settings |
| `bat sp_airlock` → `bat sp_airlock_in` | **Bonus Airlock:** Luna Relay cycling airlock (`LC126MoonbaseExt04`) |
| `bat sp_10b` / `bat sp_10a` | **Beat 10 Coda:** Mod side (save `save TRAILER-10-coda` right before walking out) / Vanilla side (zero OSF calls) |
| `bat sp_wear_con` / `sp_wear_mark1` / `sp_wear_cyd` / `sp_wear_recon` / `sp_wear_paa` / `sp_wear_ryujin` / `sp_wear_tac` | **Wardrobe:** swap the player into Constellation / Mark I / Cydonia Assault / UC Marine + Deep Recon / Power Assist Armor / Ryujin Stealth / UC Tactical Agility after any location script. Defaults: Constellation for Beats 1, 2, 10; Mark I for 3a/3b; Deep Recon for 4; Cydonia Assault for 5 |
| `bat sp_stow` / `bat sp_seal` / `bat sp_cam` / `bat sp_reset` | Helpers: instant stow, instant seal, re-lock FOV/vanity, restore defaults after shoot |

After framing any starting angle, type `save TRAILER-01` (etc.) in console so
retakes reload in one command (`load TRAILER-01`).

## Capture save set

Create hard saves at these 5–6 spots before rolling so you can reload cleanly
for multiple takes under identical lighting:

| Save | Location & setup | Beats |
|---|---|---|
| `TRAILER-01-cydonia-in` | Cydonia interior, ~6 m back from exit door `002B3BC7`. Player in Constellation suit + helmet (stowed on belt carabiner), holstered, Sarah (or crew) following. | 1, 8b, 10a, 10b |
| `TRAILER-02-cydonia-out` | Mars exterior just outside `002B3BC7`, bright directional sunlight, player & followers sealed. | 2, 3b |
| `TRAILER-03-cydonia-return` | Mars exterior ~4 m back from Cydonia entry door `002DC7E0`, player & followers sealed and ready to enter together. | 3a, 4, 5 |
| `TRAILER-04-lodge` | The Lodge main hall (warm daylight), Sarah following (plus extra followers if using *The Gang's All Here*), helmets stowed on belt. | 6a, 6b, 6c, 8a |
| `TRAILER-05-atlantis` | New Atlantis spaceport/plaza in daylight, **Hide Spacesuit in Settlements OFF**, helmet stowed on belt; pack 3–4 contrasting helmets in inventory (e.g. Cydonia Assault, Mark I or Deep Recon, UC Tactical Agility / Pirate Sniper, plus a modded standalone helmet if installed). | 6a (alt), 7a–7c |
| `TRAILER-06-airlock` *(optional)* | Inside a vanilla cycling airlock such as Luna relay (`LC126MoonbaseExt04`, chamber `00003DB4`) facing the outer door, unsealed. Captures genuine outward airlock anticipation sealing. | 1 (alt), 2 (alt) |

*(Sarah reference: `00005986`; her Constellation helmet: `00104632`.)*

## Take-by-take checklist (mapped to `trailer/raw/`)

Save each winning take directly into `trailer/raw/` using the exact filename
below (the assembly manifest in `trailer/edit_manifest.json` reads these paths
automatically). Record 2–3 takes of each beat and keep the cleanest unbroken
clip.

### Group A — Cold Open & Threshold (Beats 1 & 2)

- **`trailer/raw/01_seal_3p.mp4`** — **Beat 1: Cold Open (The Seal)**
  - *Save:* `TRAILER-01-cydonia-in` (**Manual** mode) or `TRAILER-06-airlock` (**Automatic** outward airlock activation).
  - *Action:* Third person, slightly rear-right/over-the-shoulder so the belt carabiner is clearly visible at frame 0. Walk steadily toward the exit door without breaking stride; trigger **Toggle helmet** (or activate the outward airlock door). Keep walking through the full unclip → two-handed lift → seat → hair fade.
  - *Check:* Zero belt-carabiner float, crisp single-arc pull-unclip, grounded wrist grip on shell, zero hair poke-through, authentic Lin/Heller seal clunk clearly audible.

- **`trailer/raw/02_airlock_out.mp4`** — **Beat 2: Threshold / Vacuum**
  - *Save:* `TRAILER-01-cydonia-in` → `TRAILER-02-cydonia-out` (**Automatic** mode), or `TRAILER-06-airlock` outer door opening.
  - *Action:* Step from warm interior out onto harsh lit Mars/Luna surface and walk 4–5 seconds in wide/three-quarter 3P showing the sealed silhouette against vacuum.
  - *Check:* Clean light shift, audible exterior ambience, HUD hidden (`tm`).

### Group B — First-Person Immersion (Beat 3)

- **`trailer/raw/03a_1p_remove.mp4`** — **Beat 3a: First-Person Removal**
  - *Save:* `TRAILER-03-cydonia-return` (**Automatic** mode) or `TRAILER-01-cydonia-in` (**Manual** mode).
  - *Action:* Switch to **first person**, weapon holstered. Step inside Cydonia (or press **Toggle helmet**) while walking smoothly forward and glancing gently left/right so the viewer feels free camera control. Let the full ~4 s removal + hip stow complete.
  - *Check:* Real equipped helmet mesh + material visible, fingers/wrists locked cleanly to shell, smooth alpha fade-in, retimed 1P foley audible.

- **`trailer/raw/03b_1p_equip.mp4`** — **Beat 3b: First-Person Equip**
  - *Save:* `TRAILER-02-cydonia-out` (or Cydonia interior looking toward the airlock, **Manual** mode).
  - *Action:* First person, holstered, walking slowly forward toward daylight/doorway. Press **Toggle helmet** to trigger the ~5 s 1P lift onto the head; optionally do one extra take testing mid-motion cancel/reverse if you want a reversal accent.
  - *Check:* Grounded two-handed lift, smooth alpha fade as rim crosses eyes, Lin's retimed equip clunk lands cleanly, camera stays player-controlled.

### Group C — Home & Belt-Carabiner Physics (Beat 4 — Emotional Peak)

- **`trailer/raw/04_home_carabiner.mp4`** — **Beat 4: Coming Home + Belt Carabiner**
  - *Save:* `TRAILER-03-cydonia-return` (**Automatic** mode, **Stowed helmet: Belt clip**).
  - *Action:* Walk through entry door `002DC7E0` into Cydonia in third person. Immediately angle camera to **rear-right three-quarter** so both the head removal AND the right-hip belt carabiner stay clearly framed. Keep walking smoothly as Automatic removes the helmet, swings it down to the belt carabiner, catches under 1g gravity, and sways naturally with your stride for 3–4 seconds after stowing!
  - *Check:* Confirmed animated removal (not instant fallback), clean hair fade-in, carabiner seated flush on suit belt (no gap/float), metallic latch foley + pendulum swing clearly visible, zero hip/glove clipping. **Shoot 4–5 takes—this is the signature peak of the trailer.**

### Group D — Crew: Multi-Follower Party (Beat 5)

- **`trailer/raw/05_crew_followers.mp4`** — **Beat 5: All Active Followers**
  - *Save:* `TRAILER-03-cydonia-return` (**Automatic** mode, **Companion helmets: On**). If you have *The Gang's All Here* installed, bring 2–3 human followers in distinct standalone helmets (e.g., Sarah, Sam, Andreja/Barrett); otherwise Sarah alone works great too.
  - *Action:* Walk inside Cydonia and angle/turn the camera so your followers are framed clearly in front/beside you as they enter. After your helmet comes off, hold steady or walk slowly alongside them as their helmets stagger off (~2 s delay) and clip onto their belts.
  - *Tip:* You can also grab a bonus take in `TRAILER-04-lodge` (Manual mode, pressing **Toggle helmet** once to watch the whole crew seal up with coordinated Lin & Heller variety and 0.35–0.9 s natural stagger!).
  - *Check:* Followers animate cleanly (no stuck weapon draw), distinct helmets visible, spatial actor foley audible, belt carabiner visible on followers too.

### Group E — Carry · Dialogue · Photo Mode (Beat 6)

- **`trailer/raw/06a_carry_walk.mp4`** — **Beat 6a: Under-Arm Carry**
  - *Save:* `TRAILER-05-atlantis` or `TRAILER-04-lodge` (**Manual** or **Automatic**).
  - *Action:* Starting with helmet clipped to belt, press **Carry helmet** while walking calmly through New Atlantis plaza or the Lodge hall. Let the helmet unclip smoothly into the under-arm carry and walk for ~3 s.
  - *Check:* Unbroken hip → carry transition, helmet tucked naturally under arm while walking.

- **`trailer/raw/06b_dialogue_two_shot.mp4`** — **Beat 6b: Dialogue Hold (Hero Thumbnail Beat)**
  - *Save:* `TRAILER-04-lodge`.
  - *Action:* Press **Carry helmet** so your player is holding the helmet under their arm, then walk up and initiate dialogue with Sarah (with Sarah's helmet clipped on her belt—or, for a bonus take, enter dialogue during an indoor return while Sarah is holding hers too!). Hold the two-shot for ~4–5 s.
  - *Check:* Held pose stays completely stable through dialogue camera takeover (no pop or re-seat); both characters and helmets cleanly framed.

- **`trailer/raw/06c_photo_mode_freeze.mp4`** — **Beat 6c: Photo Mode Pose Freeze**
  - *Save:* `TRAILER-04-lodge` or `TRAILER-05-atlantis` (**Manual** mode).
  - *Action:* Trigger a removal or equip (or hold under arm), pause right at the iconic mid-lift / held moment, open Starfield **Photo Mode**, and gently orbit/frame the frozen pose for ~3 s (optionally hide Photo Mode UI after 1 s so the viewer immediately sees it's real Photo Mode freezing the animation!).
  - *Check:* Both player and any animating companion stay cleanly frozen mid-pose with zero snap-back.

### Group F — Helmet Variety & Fitted Grips (Beat 7)

Shoot 3 short, crisp takes in `TRAILER-05-atlantis` or `TRAILER-01-cydonia-in`
(**Manual** mode, varied camera side/front-three-quarter framing, at least one
on a female body if convenient, showing fitted hand grips + clean belt stow):

- **`trailer/raw/07a_variety_1.mp4`** — Contrasting fitted vanilla/variant helmet (e.g., **Cydonia Assault** material variant or **Deep Recon** bubble visor).
- **`trailer/raw/07b_variety_2.mp4`** — Distinct shell silhouette (e.g., **Mark I** or **UC Tactical Agility** / **Pirate Sniper** / **Deimos**).
- **`trailer/raw/07c_variety_3.mp4`** — Either a bulky fitted shell (showing clean hand grip & hip clearance) **or** an **unmatched modded standalone helmet** demonstrating automatic runtime centering & parametric grip sizing.

### Group G — Clean Settings & Final Seal (Beat 8)

- **`trailer/raw/08a_settings_menu.mp4`** — **Beat 8a: Five Clean Settings**
  - *Save:* `TRAILER-04-lodge` (HUD ON).
  - *Action:* Open **Pause → Mod Settings → Suit Protocol → General** so all five clean controls (*Helmet mode*, *Companion helmets*, *Stowed helmet*, *Toggle helmet*, *Carry helmet*) are legible. Hover **Stowed helmet** and cycle `Belt clip` → `Tucked` → `Hidden` → `Belt clip` calmly (~3–4 s total).
  - *Check:* Crisp 100% scale UI, smooth cursor movement, no clutter.

- **`trailer/raw/08b_final_seal.mp4`** — **Beat 8b: Final Climax Seal**
  - *Save:* `TRAILER-01-cydonia-in` or `TRAILER-06-airlock` (**Manual** mode, HUD OFF).
  - *Action:* Tight, dramatic front-three-quarter or side-lit framing near the airlock threshold. Seal the helmet up cleanly (try Heller's variant if Beat 1 used Lin's!) so the visor closes into light on a crisp seal clunk.
  - *Check:* Strong silhouette and clean audio peak for the hard cut to the Title Card.

### Group H — Vanilla vs. Suit Protocol A/B Coda (Beat 10)

The A/B only lands if **everything except the mod is identical** (same save,
same door, same helmet, same camera angle, same FOV).

- **`trailer/raw/10b_coda_mod.mp4`** — **Suit Protocol side (shoot first while mod is active)**
  - *Save:* `TRAILER-01-cydonia-in` (**Automatic** mode, HUD OFF, exact recorded `fov`, locked camera).
  - *Action:* Walk straight out of `002B3BC7` onto Mars; stay steady as your helmet unclips from the belt carabiner and seals onto your head. Hold 1 second past the clunk.

- **`trailer/raw/10a_coda_vanilla.mp4`** — **Vanilla side (shoot last, after closing Starfield)**
  - *Setup:* Disable **Suit Protocol** in MO2 (leave all lighting/graphics mods identical). Launch Starfield, load the **exact same `TRAILER-01-cydonia-in` save**, apply the **exact same `fov`** and camera framing, and walk straight out of `002B3BC7`.
  - *Action:* Capture the helmet instantly and silently popping onto the head. Hold 1.5 seconds past the pop.

## Reject a take if

- Any cut-worthy glitch appears mid-motion (glove clip, hair poke-through, floating carabiner, pose pop).
- The 5-second automatic fallback fired instead of the real animation (verify in `My Games/Starfield/SFSE/Logs/Suit Protocol.log`).
- Idle vanity camera drifted during the take.
- HUD accidentally stayed visible on a gameplay beat (Beats 1–7, 8b, 10).
- In-game music accidentally leaked into the audio track.

## After the session — drop into `trailer/` and assemble

1. Place your winning `.mp4` takes into `trailer/raw/` with the filenames above.
2. *(Optional)* Place your chosen royalty-free ambient sci-fi music track at `trailer/music/bed.mp3` (or `.wav`).
3. Make sure FFmpeg is installed (`winget install Gyan.FFmpeg`, then open a new terminal).
4. Audit your captures and manifest:
   ```powershell
   python trailer/assemble_trailer.py --check
   ```
5. Inspect trim points in `trailer/edit_manifest.json` (start/end seconds per clip, music duck windows, callout timings) and render:
   ```powershell
   python trailer/assemble_trailer.py
   ```
   Output lands in `trailer/renders/suit_protocol_trailer.mp4`.
6. Restore your bindings/HUD and log any visual findings against [ACCEPTANCE.md](../../docs/ACCEPTANCE.md).
