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

### Workbench helmet skins

For the third-person Corsair check, extract only `kine_spacesuit_pirate.esm` and `kine_spacesuit_pirate - Textures.ba2` to `build/skin-inspection`. Deploy the candidate to the MO2 mod named `Suit Protocol`. The test uses the harness seed in cell `002BE3A9`, a private profile and a fresh inventory stack per cycle. It attaches the pack's White OMOD (`932`) by file and local ID. No workbench input or change to Default is needed.

```powershell
$harness = Resolve-Path '../OSF Test Harness'
$seed = (Get-Content "$harness/fixtures/fixture.json" -Raw | ConvertFrom-Json).files[0].name
$pack = (Resolve-Path build/skin-inspection).Path
$payload = @("$env:XSE_SF_MODS_PATH/Suit Protocol/SFSE/Plugins/Suit Protocol.dll", (Resolve-Path test/game/SuitProtocolCorsairTest.psc).Path) + @(Get-ChildItem $pack -File | ForEach-Object FullName)
& "$harness/Submit-GameRun.ps1" -Script 'Suit Protocol\tools\Test-Companion.ps1' -ScriptArgs @('-Action','Start','-FixtureSave',"$harness/fixtures/saves/$seed",'-CandidateData',$pack,'-CorsairSkin') -Purpose 'Check Corsair skin in hand and on the belt' -Payload $payload -Look -Wait
```

After startup, run `./test/game/Run-CorsairSkin.ps1 -Skin White`, then repeat with `Stock` and `White`. Review the worn, removal, belt, equip and restored PNGs under `build/companion-acceptance/artifacts/<run>`. The script checks the equipped armor, transitions, visible proxy and AVM counts. A successful startup or script exit alone does not establish color. Stop the owned fixture with `Test-Companion.ps1 -Action Stop` as above, recording the actual outcome even if a check failed.

For a missing-world-model test, put the same two pack files in a separate private directory. With NumPy installed, run `python test/game/build_corsair_fixture.py "<game>/Data/Starfield.esm" "<private directory>"` and point `$pack` above at that directory. This adds an override of just the Corsair armor, keeping its original worn addon. The runner requires an empty world path in the equipped armor dump and a successful worn-shell selection. Never ship this fixture.

For another plugin, use the same queue command with its extracted Data directory as `$pack`.
Replace `-CorsairSkin` with `'-HelmetPlugin','Tachy.esm'` in the argument array and pin
`test/game/SuitProtocolHelmetTest.psc` in place of the Corsair script. Use the plugin's own
name, local armor ID and editor ID. Tachy Suit 1.1 has two spacesuit helmets to check.

```powershell
./test/game/Run-ModdedHelmet.ps1 -LocalID 0x901 -EditorID Tachy_Helmet_SS -ExpectWorn
./test/game/Run-ModdedHelmet.ps1 -LocalID 0x902 -EditorID Tachy_Helmet_2_SS -ExpectWorn
./test/game/Run-ModdedHelmet.ps1 -VanillaControl -LocalID 0x2392B4 -EditorID Spacesuit_Groundcrew_Helmet
```

Compare the worn, removal, belt, equip and restored images. Verify the selected helmet matches
the worn version throughout. Stop and clean up the owned profile as above. For an offline check
with loose meshes, run `suit-protocol-grip-check --worn-shell <Data> meshes/clothes/tachy/helmet_f.nif`.

To test switching between existing stacks, use a disposable save with kine's Pirate Skin Pack and two Pirate Corsair helmets (`00066829`). Leave one stock and apply **White** to the other at a spacesuit workbench.

1. Equip the white copy. Compare the worn shell, removal in both camera views, carry, belt, fit editor and re-equip. The shell should stay white throughout.
2. Equip the stock copy and repeat. The helmet should be red again. Switch back to white and confirm that the belt follows the equipped copy.
3. Check the `[HelmetAppearance] applied` lines for `OSF_SceneProp` and `SuitProtocol_HelmetProxy`. Expect one AVM keyword on white and zero on stock. The count records calls to the engine. Only the images establish the color.

For a material swap without a workbench skin, check that the Cydonia helmet (`0003B424`) keeps its yellow details.

### Manual mode after death

Run the installed mod through the desktop watcher with a disposable save that has a spacesuit. Add
`-DeployBuild` to the script arguments only when deploying the verified build first.

```powershell
& '..\OSF Test Harness\Submit-StarfieldTest.ps1' -Action script -ScriptPath 'Suit Protocol\tools\Test-ManualDeathReload.ps1' -ScriptArgs @('-FixtureSave','C:\path\to\fixture.sfs') -TimeoutSeconds 3600
```

The test quicksaves in Cydonia with the helmet worn, then stowed. Each time it observes player death,
waits for the game to reload that quicksave and checks helmet visibility against the opposite vanilla setting.
See `build/manual-death-reload` for captures, saves and logs.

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
| `Run-FirstPersonReload` | Manual saves with the helmet on and off against opposite vanilla hide settings, including an interrupted equip | `-Automatic`, pass `-BenchDirectory` and start in breathable air with a visible suit |
| `Run-StowedHelmet` | Switch between belt clip, tucked, hidden and back | `-Automatic`, pass `-BenchDirectory` and start unsealed indoors with the Constellation helmet |
| `Run-Performance` | Frame cost in play | `-Automatic` |
| `first-person/Run-HelmetMotion` | First-person motion and camera switches | `-FirstPersonCandidate`, no `-Automatic` |
| `Run-CorsairSkin` | White and stock Corsair captures | `-CorsairSkin` with the extracted pack as `-CandidateData` |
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
