# Tests

## Offline

```powershell
pwsh tools/Test-SuitProtocol.ps1
```

This builds the DLL, runs every offline test and checks the timing limits in `performance-budgets.json`. To run
only the native tests, use `xmake test -y`.

## In game

The scripts in `game/` drive a private copy of the game setup through the sibling `OSF Test Harness` repo. Use
a disposable save.

```powershell
xmake build -y 'Suit Protocol'
```

```powershell
./tools/Test-Companion.ps1 -Action Start -Automatic -FixtureSave 'C:\path\to\test.sfs' -CandidateDll 'build/revival/windows/x64/releasedbg/Suit Protocol.dll' -CandidateData dist
```

```powershell
./test/game/Run-Follower.ps1
```

```powershell
./tools/Test-Companion.ps1 -Action Stop -Outcome passed -ResultMessage 'what you saw'
```

Results and captures go to `build/companion-acceptance`. A pass only covers state, so look at the captures too.

For the hip preview, pass `-CandidateSettings` with the root of an OSF Settings test harness build
to the automatic fixture. Select a **Hip position** slider with a separate helmet and suit equipped.
Check the clip and helmet at zero, while dragging, and after a reset. Compare the same offsets in
third person with the helmet stowed. The preview uses a resting pose while gameplay allows swing.

| Script | Checks | Start with |
| --- | --- | --- |
| `Run-Companion` | Player and follower cycles, interruptions, save/load | No `-Automatic` |
| `Run-Follower`, `Run-CompanionLifecycle` | Joining, waiting, dismissal, travel | `-Automatic` |
| `Run-GangsAllHere` | Two followers | `-Automatic -GangsAllHere` |
| `Run-HeldDialogue` | Holding the helmet through dialogue | `-Automatic` |
| `Run-Airlock` | Sealing in a real airlock. Run `-Check Prepare` first | `-Automatic -AirlockCandidate` |
| `Run-ManualExposure` | Manual mode going into vacuum | `-Automatic` |
| `Run-Performance` | Frame cost in play | `-Automatic` |
| `first-person/Run-HelmetMotion` | First-person motion and camera switches | `-FirstPersonCandidate`, no `-Automatic` |
| `Run-Deferrals`, `Run-DoorReversal`, `Run-HelmetVariants`, `Run-HelmetVisibility` | Waiting, doors, helmet models | `tools/Test-Arrival.ps1` |
| `Run-InstalledHelmetCycles`, `Run-InstalledHelmetExclusions` | Modded helmets | `tools/Test-HelmetFits.ps1` |

The other scripts each check one narrow case. `Run-SimplifiedSettings` takes over the keyboard.

## Before a release

Play these by hand and watch from the side and behind:

- Cydonia and back with a follower, in third and first person.
- Toggle, carry and reverse mid-animation.
- All three **Stowed helmet** options.
- Dialogue and Photo Mode while holding the helmet.
- Save and load mid-animation.
- A bulky helmet, a modded helmet and a female character.
