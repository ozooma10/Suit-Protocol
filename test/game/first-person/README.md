# First-person helmet playback

Suit Protocol plays a dedicated first-person OSF Animation scene in each
direction (`suitprotocol.helmet_1p_equip`, `suitprotocol.helmet_1p_remove`) when
the standing player toggles a standalone helmet in first person. Both scenes
target Starfield's first-person skeleton (`skeleton: "firstPerson"`,
`mask: "arms"`) and require a holstered weapon. The player may walk, sneak and
look around while they play. Any standalone helmet whose ground model can be
carried plays them; an unfitted one receives automatic runtime centering and
mesh-sized hand grips (falling back to the default Constellation grip if its
ground geometry cannot be read). The armor stays equipped throughout.

The builder reads the shipped Lin equip, the un-surfaced removal reference, and
the hip stow motion. It bakes them at 30 fps onto the stock first-person arm
hierarchy (`dist/OSF/SuitProtocol/Animations/helmet_1p_equip.af` and
`helmet_1p_remove.af`). Because OSF Animation only masks the arm bones
(`mask: "arms"`), the camera stays under player control while walking, sneaking,
and looking around. Both arms and the hand prop follow the same head-relative
transform, with a pitch around the shoulder line during the overhead lift. That
preserves the finger grip as the helmet approaches the first-person camera.
During the under-chin adjustment, a two-joint solve brings the wrists back toward
the collar and below the eyes. It eases out before the hands grasp the shell.

| Motion | Pickup | Handoff | Length |
|---|---|---|---|
| Equip | Starts with the helmet in hand | Seat at frame 53 (1.77 s) | 147 frames |
| Remove | Head release at frame 21 (0.70 s) | Right hip at frame 114 (3.80 s) | 123 frames |

On equip, the helmet shell fades out over the last 0.30 s before it seats.
On removal, it fades in over 0.30 s from the moment the hands pick it up.
The gloves stay visible throughout both fades.

Each idle starts one listener-relative sound on the frame it begins. Equip
plays Lin's MQ101 helmet event from the game's sound bank; the idle opens three
frames after her third-person cue, so the contact peak lands 0.1 s after the
seat. Removal plays `helmet_unequip_foley_1p.wav`, the third-person removal and
stow foley cut to this idle: hand contact at frame 13, head release at 21 and
hip contact at 114. Cancelling, reversing or leaving first person stops the
sound. A finished motion lets its tail ring out.

Both clips start at frame 42 of the original route. Equip opens on Lin's
two-handed lift, and removal opens as the hands leave the collar for the visor.
OSF Animation attaches a cloned ground model of the equipped armor on
`R_AnimObject1` of the player's first-person skeleton with first-person render
flags (`0x1008`) so the shell renders on the first-person depth layer and
properly occludes the gloves. Suit Protocol applies the equipped item's material
swaps and carried alignment, drives face-fade via `GeometryModelFade`
(`Channel::MaterialAlpha`), and applies each helmet's wrist, finger, and
`R_AnimObject1` grip adjustments live in memory via `OSF_RegisterClipPoseV1`—
requiring zero ESMs, zero placeholder slot files, and zero runtime disk writes.
Source motion credits and local-use terms are in
[THIRD_PARTY.md](../../../THIRD_PARTY.md). The production clips live in
`dist/OSF/SuitProtocol/Animations/`. To regenerate them, install
`authoring/requirements.txt`, set `SUIT_GLB2AF` to the glb2af checkout and run
`python test/game/first-person/build_fixture.py "<game>/Data/Starfield.esm" dist`
from the repository. The builder extracts the rigs into a temporary directory.

## In-game check

The shortened Constellation clips completed in QASmoke on December 4, 2026.
On first use, the native idle started 35–36 ms after the manual command.
Timed captures showed the first glove at 0.33 s on equip and 0.30 s on
removal. Both directions also completed after reversing at the helmet handoff.

On December 3, 2026 the final retarget passed both complete motions and all
four camera switches on a standing male player in QASmoke, Starfield
1.16.244.0. The first-person capture shows the opening of the helmet passing
the eyes in both directions. Third-person checks showed one helmet on the
right hip after removal and one on the head after equip. Switching early
restored the starting placement. Switching after the handoff kept the new
placement. The base animation archive supplied all three graph files checked.

On December 4, equip and removal passed on Constellation (`001E2B17`), Deimos
Miner (`00026BF0`), and Cydonia Assault (`0003B424`) in the same session.
Both directions also passed on the private offset-mesh helmet from
`build_helmet_fixture.py`, with its installed alignment, an instance material
swap, and a custom 25-degree left-thumb curl on the Cydonia preset. The encoded
clips changed the intended thumb track. During the firm two-handed hold,
independent decoding measured less than 0.1 mm of wrist travel relative to the
shell on Constellation and the custom helmet. All four camera interruption
cases restored the expected hip visibility. Equipping a different helmet
during pickup released the original hand model.

## Running the fixture

From the Suit Protocol repository, set `$seed` to the local harness's QASmoke
fixture save. The builder uses the authoring Python dependencies, the sibling
`glb2af` tools and CALUMI DLL, and the installed Steam game and CK.

```powershell
$prototype = Join-Path $PWD 'build/first-person-retarget'
$bench = Join-Path $prototype 'session'
xmake f -y -m releasedbg -o "$prototype/bin"
xmake build -y "Suit Protocol"
$dll = Join-Path $prototype 'bin/windows/x64/releasedbg/Suit Protocol.dll'
./tools/Test-Companion.ps1 -Action Start -FirstPersonCandidate -BenchDirectory $bench `
    -FixtureSave $seed -CandidateDll $dll -CandidateData dist
foreach ($direction in 'Equip','Remove') {
    foreach ($case in 'Complete','BeforeCommit','AfterCommit') {
        ./test/game/first-person/Run-HelmetMotion.ps1 -BenchDirectory $bench -Direction $direction -Case $case
    }
}
```

The runner uses Manual mode and requests a breathable environment in the copied
QASmoke save. Each case records the worn armor, stable state, hip visibility and
parent, and a third-person capture. The complete case also captures the first-person
motion. Use `-Helmet 00026BF0` to test Deimos, or pass the runtime form ID of a
fitted helmet. Use `-Case SwapInHand -ReplacementHelmet 0003B424` to test
changing equipment during pickup. Inspect the frames for visible contact and one helmet at the expected
location, then close the owned fixture with `Test-Companion.ps1 -Action Stop
-BenchDirectory $bench -Outcome passed` or `failed` as appropriate.
