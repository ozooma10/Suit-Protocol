# First-person Constellation helmet

The private test-hook build plays a dedicated idle in each direction when the
standing player toggles `001E2B17` in first person. Both idles target
`Human_1stPersonRoot.agx` using `DynamicIdle` and require a stationary player
with a holstered weapon. The armor stays equipped throughout.

| Motion | Pickup | Handoff |
|---|---|---|
| Remove | At 1.13 s the hand prop appears and Suit Protocol hides the worn helmet. | At 4.60 s the hand prop disappears and the hip copy becomes visible. |
| Equip | At 0.90 s the hand prop appears and Suit Protocol hides the hip copy. | At 3.70 s the visor covers the rim crossing the eyes. At 4.03 s Suit Protocol commits the worn helmet and the view clears. |

The fixture builder takes the local Player Helmet Animation 1.0 BA2 by EagleFour.
It uses its equip, removal and stop clips and its Constellation hand model as private
test inputs. It generates new idle and animation-object records and a private
copy of Starfield's `HoldAtBlackImod` for the visor crossing. A game-screen fade
interrupted the first live trial before the hand cue. The image-space effect
lets the existing travel interrupt stay active. The fixture has no graph
override. Generated assets belong in the ignored build directory.

## Live result

On 2026-12-03, Starfield 1.16.244.0 played the complete sequence in QASmoke.
The captures show both gloved hands lowering the striped helmet past the eyes.
After returning to third person, the head was bare and one helmet sat on the
right hip. The native dump reported `location=stow desiredVisible=true` on
`C_Hips` with armor `001E2B17` equipped. Switching before hand contact kept
the helmet worn and the hip empty. Switching after the draw produced the same
hip endpoint as a completed removal. The only provider of the first-person
root, first-person melee actions, and biped idle-turning graphs in the final
fixture was the base game's animation archive.

In the equip trial, the hip copy disappeared when the hands picked up the
helmet. The recording showed both hands lifting it into view and a brief
blackout as the rim crossed the eyes. Switching to third person during the
lift restored one helmet to the right hip. Switching just after the helmet
seated, or after the animation finished, showed it worn with an empty hip.
All six completion and camera-switch cases passed on the final build.

## Running the fixture

From the Suit Protocol repository, set `$archive` to the downloaded
`PlayerHelmetToggle - Main.ba2` and `$seed` to the local harness's QASmoke
fixture save. This example uses the workspace's installed Steam game and CK.

```powershell
$prototype = Join-Path $PWD 'build/first-person-prototype'
$data = Join-Path $prototype 'data'
$bench = Join-Path $prototype 'session'
$game = 'C:\Program Files (x86)\Steam\steamapps\common\Starfield'
$imports = (Resolve-Path '../PapyrusSource').Path
$source = (Resolve-Path 'test/game/first-person').Path
$env:XMAKE_CONFIGDIR = Join-Path $prototype 'xmake'
xmake f -y -m releasedbg -o "$prototype/bin" --suit_test_hooks=y
xmake build -y "Suit Protocol"
python "$source/build_fixture.py" $archive "$game/Data/Starfield.esm" $data
New-Item -Force -ItemType Directory "$data/Scripts" | Out-Null
& "$game/Tools/Papyrus Compiler/PapyrusCompiler.exe" SPFirstPersonRemoval.psc `
    "-i=$source;$imports" "-o=$data/Scripts" "-f=$imports/Starfield_Papyrus_Flags.flg"
$dll = Join-Path $prototype 'bin/windows/x64/releasedbg/Suit Protocol.dll'
./tools/Test-Companion.ps1 -Action Start -FirstPersonCandidate -BenchDirectory $bench `
    -FixtureSave $seed -CandidateDll $dll -CandidateData $data
foreach ($direction in 'Equip','Remove') {
    foreach ($case in 'Complete','BeforeCommit','AfterCommit') {
        ./test/game/first-person/Run-HelmetMotion.ps1 -BenchDirectory $bench -Direction $direction -Case $case
    }
}
```

The runner uses Manual mode and requests a breathable environment in the copied
QASmoke save. Each case records the worn armor, stable state, hip visibility and
parent, and a third-person capture. The complete case also captures the first-person
motion. Inspect the frames for visible contact and one helmet at the expected
location, then close the owned fixture with `Test-Companion.ps1 -Action Stop
-BenchDirectory $bench -Outcome passed` or `failed` as appropriate.
