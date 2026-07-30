# Development notes

## Architecture

```text
game / auto-hide mod / manual API
              |
              v
       RuntimeService queue
              |
              v (PlayerUpdateEvent, game thread)
     transactional Protocol core
        |                 |
        v                 v
 helmet display AV   OSF native scene API
                          |
                    timed OSF cues/end
                          |
                    static Papyrus bridge
                          |
                          +----> RuntimeService queue
```

The core never calls Starfield or OSF directly. `IRuntime` is the only side
effect boundary, which lets interruption behavior run in an ordinary test
process.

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

## Next technical spikes

1. Confirm the helmet display actor value applies promptly in first and third
   person across breathable interiors, exterior hazards, and 3D rebuilds.
2. Replace the temporary salute scenes with authored full and quick clips.
3. Resolve the worn slot-36 `TESObjectARMO`, enumerate its `TESObjectARMA`
   display models, and determine which vanilla/modded geometries can be cloned
   into a detached proxy without skinning artifacts.
4. Add a proxy owner with only three legal locations: hand, stow, destroyed.
   Every method must remain idempotent.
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

Mutation is queued and drained on `PlayerUpdateEvent`, so Papyrus callers never
invoke OSF or actor-value writes from a VM worker thread.

