# Development

## Design rules

- **Vanilla decides, the mod performs.** Starfield decides when a helmet is worn. The mod only animates it.
- **The real helmet stays equipped.** Only its visibility changes, never stats, oxygen or equipment.
- **No animation beats a bad animation.** If the moment isn't clean, wait or use the instant swap.
- **No plugins.** No ESM/ESP, and shipped meshes use vanilla materials.

## How it works

`RuntimeService` runs everything once per frame. Events, hotkeys, settings and Papyrus calls only queue
commands for it.

| Piece | Job |
| --- | --- |
| `AutoPolicy` | Decides when Automatic mode should seal or unseal |
| `Protocol` | State machine for one actor's helmet: head, hand or hip |
| `StarfieldRuntime` | Engine side for one actor: scenes, visibility, hair, hip model |
| `CompanionSession` | A separate `Protocol` and runtime for each follower |
| `HelmetGripRuntime` | Fits the hands to each helmet during the shared clips |

`src/Core` has no engine code and is covered by the native tests. `src/Integration` is the engine side.

OSF Animation plays the scenes and owns the helmet in the hand. Suit Protocol owns the helmet on the hip.
Scene cues tell it when to swap them. See [authoring](../authoring/README.md#scene-cues).

At `kPostDataLoad`, Suit Protocol checks the Animation version and registers for per-save persistence.
Animation publishes its frame service during its own `kPostDataLoad` callback. Suit Protocol waits for
`kPostPostDataLoad` to request that service, so either plugin can load first.

### Threads

Touch the engine only from `RuntimeService::Tick`, which runs in OSF Animation's frame callback. From
anywhere else, queue a command. Commands from before a load are dropped.

### Automatic mode

- Helmet visibility is controlled by hooking `Actor::ComputeApparelVisibilityMask` (vtable slot `0x134` on
  `Actor` and `PlayerCharacter`, plus all seven direct engine call sites) rather than mutating cosmetic Actor
  Values (`000B120B`, `000B120D`, `000A73F8`). The hook overrides only the helmet and headwear bits (`0x12`)
  while the actor's spacesuit body bit (`0x01`) is shown.
- On Steam 1.16.244, Papyrus calls to `ActorShouldShowSpacesuitHelmet.IsTrue(player)` (`000BEA53`)
  follow the same head visibility cues. Scripts such as Atmospheric Audio see the change on their next
  check. Loading, unmanaged helmets, other actors and other conditions keep their original results.
- Safe-air decisions come from Starfield's unmodified visibility mask together with the pure environment
  conditions (`000B1205` not-breathable and `0011F365` hazardous), checked per actor.
- It waits while the actor is busy: combat and 4 s after, weapon drawn, menus, dialogue, furniture,
  swimming or another scene.
- A removal waits as long as it has to. A seal in unsafe air snaps on after 5 s.
- Arriving somewhere unsafe behind a fade or load starts already sealed. At a seamless door, which has neither,
  a running seal plays on and a missing one animates.
- Opening the outer door of a vanilla airlock seals early. So does a load door to an exposed exterior if it
  takes more than 0.75 s to open. Ship hatches are too quick. The helmet stays on while that door is open and
  the player is within 12 m of it.
- **Toggle helmet** overrides all this until the area changes or the air turns unsafe.

### Followers

The roster is vanilla's `ActiveFollowers` collection, so multi-follower mods work. Papyrus polling is the
fallback. Each follower uses its own surroundings and starts a moment after the player, nearest first.
Suit Protocol never forces or promotes companion spacesuits (`000A73F8`): followers enroll only while
Starfield or installed companion/spacesuit mods already show their spacesuit (`0x01` set in the unmodified
visibility mask), and release cleanly without suppressing re-enrollment whenever their spacesuit is hidden.

### Saves

Manual mode stores the player's last committed helmet position in the `.osf` sidecar (`MANU` v1).
On load, a stowed helmet stays stowed only where hiding is allowed. Missing records default to worn.
Automatic mode ignores this record. Neither mode resumes an interrupted animation.

Suit Protocol does not mutate cosmetic Actor Values during normal play. On loads of older v1.0.x / v1.1.0
saves whose `.osf` sidecar recorded owned `000B120B`, `000B120D`, or `000A73F8` values, a one-shot migration
restores any still-matching values back to their saved baselines and clears the record.

## Papyrus compilation

```powershell
$base = 'C:\Modding\Starfield\PapyrusSource'
$compiler = 'C:\Program Files (x86)\Steam\steamapps\common\Starfield\Tools\Papyrus Compiler\PapyrusCompiler.exe'
& $compiler "$PWD\dist\Scripts\Source" "-i=$PWD\dist\Scripts\Source;$base" "-f=$base\Starfield_Papyrus_Flags.flg" "-o=$PWD\dist\Scripts" -all
```

## Engine notes

Found on 1.16.244. Full notes are in the OSF RE repo under `tools/ghidra/context_repo/modules`.

- `Clone3D` needs a null requester or the helmet comes back without geometry. On each new clone,
  `HelmetAppearance` replays the model and instance material swaps, then the instance's AVM skin keywords.
  The wearer selects the sex-specific variant. See `rendering.helmet_clone_materials`.
- An empty world path on a standalone helmet selects the wearer's third-person ARMA on 1.16.244.
  `RigidHeadPieces` keeps one unambiguous model with at least 100 rigid head vertices in total.
  The shell reader supports embedded and external meshes. It omits shapes with fewer than half their
  vertices rigidly attached to the head. Non-head bones in a shared shape are held in
  the bind pose so a visor or faceplate on that shape comes along. Parsed shapes are cached by worn mesh
  path, and a path that has built one private copy skips the preflight. A failed preflight keeps the
  instant toggle.
- `CreateWornHelmet` binds a detached clone to private anchors in Constellation prop space. No bones
  point at the actor. OSF Animation may log a failed `Clone3D` attempt for the missing world model.
  Suit Protocol attaches its own copy at the appearance cue, swaps it for the belt copy at handoff,
  releases it at scene cleanup and uses the same model and appearance path for the belt. Fit previews
  still require a dropped model.
- `UsesBorrowedHelmetModel` compares the dropped mesh and all sex-selected addon paths with the
  shipped grip library. A known dropped path with no matching worn mesh triggers a worn shell attempt.
  Normal pairs, including workbench skins and extra accessories, keep their dropped model. Paths alone
  cannot detect a replacer that overwrites the original files. Catalog fits, exclusions and explicit
  carried alignments take priority. If a private shell can't be prepared, the dropped model stays in use.
  OSF still owns the scene prop. Only its visual children are replaced, and the belt gets a separate copy.
  The ARMO, shared source geometry and dropped item stay unchanged.
- CommonLibSF reads armor slot fields as zero. Match helmets by model path instead.
- Refresh only the helmet and headwear bits of a follower's apparel mask. Refreshing the whole outfit made
  suits disappear after a load.
- Hair is faded with opacity. Culling and morphing it were tried and dropped.
