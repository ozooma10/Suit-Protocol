# Development notes

## Architecture

```text
game / auto-hide mod / manual API
              |
              v
       RuntimeService queue
              |
              v (game-thread task)
     transactional Protocol core
        |                 |
        v                 v
 helmet display AV   OSF native scene API
        |                 |
        |            timed OSF cues/end
        |                 |
        |            static Papyrus bridge
        |                 |
        +---- proxy owner <+
              |
       equipped ARMO Clone3D
              |
          R_Wrist / C_Hips
```

The core never calls Starfield or OSF directly. `IRuntime` is the only side
effect boundary, which lets interruption behavior run in an ordinary test
process.

The proxy owner retains the exact cloned `NiAVObject` and the player 3D root
that owned it. Cleanup removes only that pointer from its recorded parent. An
equipment change or player-root regeneration invalidates and destroys it.

## Papyrus compilation

Run from the project root:

```powershell
$compiler = 'C:\Program Files (x86)\Steam\steamapps\common\Starfield\Tools\Papyrus Compiler\PapyrusCompiler.exe'
$imports = @(
  "$PWD\dist\Scripts\Source",
  'C:\Modding\Starfield\OSF Animation\dist\Scripts\Source',
  'C:\Modding\Starfield\PapyrusSource'
) -join ';'
$flags = 'C:\Modding\Starfield\PapyrusSource\Starfield_Papyrus_Flags.flg'

& $compiler SuitProtocolNative.psc "-i=$imports" "-f=$flags" "-o=$PWD\dist\Scripts"
& $compiler SuitProtocol_OSFBridge.psc "-i=$imports" "-f=$flags" "-o=$PWD\dist\Scripts"
```

If the flags file is instead installed under the game directory, point
`$flags` at `Data\Scripts\Source\Starfield_Papyrus_Flags.flg`.

## Proxy validation sequence

With a vanilla helmet equipped, run these individually from the console:

```text
cgf "SuitProtocolNative.DebugDumpHelmet"
cgf "SuitProtocolNative.DebugShowHandProxy"
cgf "SuitProtocolNative.DebugStowProxy"
cgf "SuitProtocolNative.DebugClearProxies"
```

Inspect `Suit Protocol.log` after each command. Do not tune transforms until the
log confirms a clone and the intended target node. The artist-authored hand
pose turns the ground-model frame -90 degrees around local Y so the wrist meets
the helmet's neck rim; its native profile also includes the -90-degree local-Z
bone-axis conversion described below.
The standard attachment transforms were measured against the exact
Constellation suit and helmet in Blender. Starfield Animation IO gives Blender
bones a -90-degree local-Z display-axis correction. The hand guide cancels that
correction on `SP_R_Wrist_Node`. The persistent stow guide instead uses a
captured live-game idle `C_Hips`-from-root matrix because the animation rig's
late-clip hip pose differs from Starfield's idle pose. Local guide values under
either node are native NiNode transforms and can be copied directly into a
helmet profile.

`TESBoundObject::Clone3D` provides the smallest safe detached-object spike, but
it may expose an inventory/world model rather than the worn ARMA geometry and
may return no visual for armor without an inventory representation. The runtime
logs all ARMA model paths needed for the next loader spike. It does not fabricate
a reference, touch inventory, or detach a node owned by vanilla.

## Next technical spikes

1. Validate `Clone3D`, `R_Wrist`, and `C_Hips` with representative helmets, then
   tune outliers in `profiles.json`.
2. If `Clone3D` has no usable visual, add a verified asynchronous BSModelDB/ARMA
   loader rather than calling unknown relocations.
3. Verify cleanup across equipment changes, cell transitions, save/load, and
   player 3D regeneration.
4. Replace the temporary salute scenes with authored upper-body clips (played
   absolutely under the role's `"mask": "upperBody"` whitelist) and align
   their prop-hand pose to the tuned profile.
5. Add ship transition registration only after a reliable player-ship exit
   discovery spike. Unknown doors must remain untouched.

## External request API

`SuitProtocolNative.RequestState` arguments:

| Argument | Values |
|---|---|
| sealed | `false` unsealed, `true` sealed |
| reason | `0` unsafe, `1` manual, `2` combat, `3` external, `4` safe-area, `5` cosmetic |
| priority | `10`, `20`, `30`, `40`, `50`, `60` |
| style | `0` full, `1` quick, `2` instant |

Mutation is queued and drained on the game thread, so Papyrus callers never
invoke OSF, actor-value writes, inventory reads, or scene-graph mutations from a
VM worker thread.
