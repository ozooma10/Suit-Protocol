# Helmet animation sources

For current behavior, see [SCENE-CONTRACT.md](SCENE-CONTRACT.md). The five shipped
`.af` files are authored inputs. Read the Room conversions and the locally derived
Lin equip/removal motion are credited in `THIRD_PARTY.md`; old salute spikes and Studio route exports are not
the current animation set.

The current contact AFs include the higher-arc clearance pass. Run
`python authoring/refine_helmet_clearance.py --preview` to regenerate both from
the accepted clips pinned in Git. This adjusts arm rotations, preserves the
source hand grips and seated fit, and produces the F62-69 removal / F65-71 equip
hair cues. See [clearance refinement](../docs/HELMET_CLEARANCE.md). The older
builders below reproduce the baseline before this final pass.

The Python helpers are retained as historical Blender tools, not build or
packaging steps. They may need path updates before reuse:

- `build_blender_scene.py`: assembles the Constellation suit/helmet reference from locally extracted NIF/mesh assets and the earlier control rig.
- `retime_helmet_handoff.py`: retimes the earlier head handoff action in memory.
- `export_suit_preview_glb.py`: exports preview meshes for the retired Studio workflow; source material, not a supported live-game integration.

Private inputs live in `authoring/local-assets/` and `authoring/local/`. Game
geometry must come from the user's installation and is not a release asset.
The generator, route export/manifest/overlay, and sidecars were removed because
current Animation no longer consumes them. Edit the scene JSON directly and run
the core suite; visual acceptance remains a separate game session.

`align_helmet_contact.py` produced the previous removal and equip
clip. It derives the ground-model-to-head transform from matching Constellation
shell vertices and the worn NIF's skin binding, then replaces only the packed
`R_AnimObject1` track. See [contact alignment](../docs/HELMET_CONTACT_ALIGNMENT.md)
for inputs, reproduction, and the remaining live acceptance gate.

`clip_native_animation.py` crops locally extracted native AF motion with sparse-key
boundary interpolation, original timing, source/output hashes, and a round-trip
motion comparison. It also runs the OSF native AF importer and can render a skeletal
preview. The MQ101 Lin/Heller equip candidates and their exact crop/handoff frames
are documented in `local/mq101-helmet-equip/README.md`. They are private authoring
inputs. The accepted Lin candidate now supplies the normal equip clip:

- `prepare_mq101_preview.py` fits the native carrier to Constellation and rebases
  it onto `R_AnimObject1`; the isolated console preview remains available.
- `integrate_lin_equip.py` adds the 12-frame pickup/held blend lead-in, checks the
  entire motion round trip and seated fit, and runs the native AF importer.
- Its verified `build/lin-equip/helmet_held_to_head.af` is copied to
  `dist/OSF/SuitProtocol/Animations/helmet_held_to_head.af`. The scene cues use
  hide F68, release/reveal/seal F71, and prop destruction F73.

The pre-integration equip AF and scene JSON are retained in
`build/lin-equip/before/`. Pickup, hold, stow, and native cleanup are unchanged.
These are locally derived game assets for this test deployment;
source extracts and preview payloads stay outside release packaging.

`prepare_lin_removal_preview.py` builds a separate removal candidate under
`local/lin-removal-preview/Data`, with evidence in `build/lin-removal-preview`.
It reverses fitted Lin frames 140-120, blends across the repeated chin adjustment
to frame 82 over eight frames, then reverses 82-0. Twelve leading frames allow
the native entry blend; eighteen trailing frames blend into the preserved pre-Lin
endpoint. The contact clip is 141 frames / 4.667 seconds; existing hold and stow
stages follow it. Hair/hood suppress at F62, the seated helmet handoff commits at
F63, and hair returns at F66 while the shell still overlaps the head.

After installing the separately generated pack and current native DLL/PEX,
start with the Constellation helmet visibly sealed, open the console, run
`cgf "SuitProtocolNative.DebugPreviewLinRemoval"`, and close the console.
The private scene is carried by one protocol request; normal toggle scene IDs
are unchanged. The usual safety checks, interruption cleanup, load reset,
countermand, and stow handling apply. The preview finishes unsealed; use the
normal toggle to equip again.

The user accepted this preview in game. Its exact AF bytes now supply the normal
`helmet_head_to_held.af`, with the same F62/63/66 cues in both removal scenes.
The private command remains available, but ordinary toggles need no preview
command. The old clip and scene JSON are backed up under `build/lin-removal/before`.
The builder reads its pinned endpoint from
`local/lin-removal-preview/original_removal_endpoint.af` so future regeneration
does not accidentally consume the promoted clip as its own source.
