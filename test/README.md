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
./tools/Test-Companion.ps1 -Action Start -Automatic -FixtureSave 'C:\path\to\test.sfs' -CandidateDll 'build/windows/x64/releasedbg/Suit Protocol.dll' -CandidateData dist
```

```powershell
./test/game/Run-Follower.ps1
```

```powershell
./tools/Test-Companion.ps1 -Action Stop -Outcome passed -ResultMessage 'what you saw'
```

Results and captures go to `build/companion-acceptance`. A pass only covers state, so look at the captures too.

### Helmet Fit Editor

Use the automatic fixture above with a suit and helmet equipped. The candidate DLL's two adjacent SWFs are staged with it. Check the normal and large-text menus.

1. Verify **Hip position** contains only **Helmet Fit Editor**. Select **Open** and check that Settings closes, the game stays paused and the cursor works in the editor.
2. Move the marker with the mouse and right stick, rotate and zoom. Verify a dirty fit blocks helmet selection until saved or discarded. Verify the editor has no rebuild button.
3. Choose a helmet on another page. Save the fit, exit to gameplay, then reopen from Home and confirm the fit persisted. Back from the gallery must return to the editor.
4. Try an empty helmet slot and no suit. Close the editor and select **Advanced → Rebuild Thumbnail Cache**. Verify the gallery starts directly, cancel midway and check that completed thumbnails remain. Verify the cursor and game controls recover when the menu closes.

Capture any step with `./tools/Test-Companion.ps1 -Action Capture -Name editor`. The editor runs in Suit Protocol and needs no Settings test commands.

| Script | Checks | Start with |
| --- | --- | --- |
| `Run-Companion` | Player and follower cycles, interruptions, save/load | No `-Automatic` |
| `Run-Follower`, `Run-CompanionLifecycle` | Joining, waiting, dismissal, travel | `-Automatic` |
| `Run-GangsAllHere` | Two followers | `-Automatic -GangsAllHere` |
| `Run-HeldDialogue` | Holding the helmet through dialogue | `-Automatic` |
| `Run-Airlock` | Sealing in a real airlock. Run `-Check Prepare` first | `-Automatic -AirlockCandidate` |
| `Run-ManualExposure` | Manual mode going into vacuum | `-Automatic` |
| `Run-StowedHelmet` | Switch between belt clip, tucked, hidden and back | `-Automatic`, pass `-BenchDirectory` and start unsealed indoors with the Constellation helmet |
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
