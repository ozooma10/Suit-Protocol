# Vanilla helmet carry review

[Open the gallery of 68 in-game captures](vanilla-helmet-carry-review.html).

This pass covered the 17 remaining playable spacesuit-helmet loadouts in the 57-entry Helmet Studio inventory. The two Armada finishes share a carried mesh and grip. The installed official add-ons are included. The other 20 entries outside the playable spacesuit category comprise 11 apparel items, six integrated suits and three NPC-only items.

The orange miner suit supplied the gloves on both player bodies. Each equipped armor ran the Automatic removal in the studio. The in-hand measurements use the live frame-72 bone transforms and LOD0 triangles. The hip was inspected after the visible proxy settled on `C_Hips`. The existing Constellation stow also meets the miner suit at the thigh and sleeve, so seated belt contact is expected. Idle movement and different suits change those clearances.

| Helmet | Release decision | Male L / R (mm) | Female L / R (mm) | Findings |
| --- | --- | ---: | ---: | --- |
| Armada Armored Space Helmet | Minor hip polish | 1.3 / 0.6 | 0.9 / 0.4 | The armored trim keeps its own appearance and both gloves reach the shell. The resting male glove grazes the stowed helmet. Its triangles separated after a 0.5 mm outward test shift. |
| Armada Space Helmet | Minor hip polish | 1.3 / 0.6 | 0.9 / 0.4 | The hand fit matches the armored Armada shell. On the male body the idle glove meets the stowed shell. A 1.5 mm outward test shift separated them in the captured pose. |
| Deep Recon Space Helmet | Ready | 0.8 / 0.8 | 1.4 / 1.1 | A 0.1 mm carried-model correction clears the original right-glove crossing near frame 69. The bubble visor stays between the gloves, and the resting glove clears the shell on the hip. |
| Extreme Temperature Entry Helmet | Hip placement | 0.5 / 1.9 | 0.8 / 0.7 | Both hands meet the carried helmet during the lift. The wide side housing runs into the hanging glove at the hip on both bodies. This needs a hip-specific placement. |
| Ground Crew Space Helmet | Lamp alignment | 1.1 / 3.4 | 0.5 / 0.9 | The main dome and visor align closely. The carried model differs around the flashlight by about 20 mm at the 95th percentile. The resting female glove also grazed the shell in one idle sample. |
| Hyper Padded Space Helmet | Hip placement and grip | 0.6 / 4.4 | 0.8 / 1.4 | The wide shell overlaps the resting glove at the hip on both bodies. At frame 72 the male right glove is about 4.4 mm from its nearest surface. |
| Luxurious Space Helmet | Ready | 0.6 / 0.8 | 0.7 / 0.9 | Both gloves reach the narrow shell. The raised fingertips leave visible space above the crown while other parts of each glove make the grip. The helmet settles beside the belt. |
| Mark I Space Helmet | Ready for carry | 1.0 / 2.9 | 1.5 / 0.7 | The visor stays centered between the hands and hangs clear of the resting glove. A localized shell detail still differs between the worn and carried assets, up to 20 mm across a small patch. |
| Pirate Charger Space Helmet | Carried-model details | 3.2 / 2.7 | 1.1 / 0.6 | The main shell and the visor markings align. Several secondary pieces and light surfaces differ by roughly 9–22 mm between the worn and carried models. |
| Pirate Sniper Space Helmet | Ready for carry | 2.0 / 0.9 | 1.2 / 1.4 | The faceplate stays between the gloves and the helmet seats on the hip. A small shell patch differs by up to 9.8 mm between the two source models. |
| Power Assist Armor Helmet | Ready | 0.9 / 0.9 | 1.4 / 1.0 | Both hands reach the red shell during the lift. The pointed chin remains visible and the helmet clears the resting glove at the belt. |
| Ryujin Stealth Space Helmet | Ready | 0.7 / 0.4 | 0.8 / 0.5 | The narrow black shell has contact near both hands at frame 72. There is visible space above the fingertips. The helmet settles clear of the resting glove on both bodies. |
| Scavenger Helmet | Visor shape | 1.5 / 0.5 | 1.2 / 0.6 | The shell and the hip pose align. The carried visor’s shape differs from the worn visor by up to 30 mm. Moving the entire helmet would displace the correctly aligned shell. |
| Space Trucker Space Helmet | Ready for carry | 0.8 / 3.7 | 0.8 / 1.5 | The blue shell and gold visor sit correctly at the hip. The male right glove is the looser side during the lift, about 3.7 mm from the surface at frame 72. |
| UC Tactical Agility Helmet | Ready | 1.2 / 1.0 | 0.9 / 0.6 | The real multi-slot armor selected its dedicated carried model in Automatic mode. The grips flank the visor and the shell hangs clear of the resting glove. |
| Va'ruun Assault Helmet | Shell geometry | 1.3 / 0.5 | 1.3 / 0.8 | The visor and most of the helmet align. On one side of the shell, 198 worn vertices are over 20 mm from the carried surface, with an extreme difference of 71 mm. |
| Va'ruun Space Helmet | Ready for carry | 0.9 / 1.1 | 1.3 / 1.7 | The visor and main shell align in hand and on the hip. A secondary light surface differs by up to 7.9 mm between the worn and carried assets. |

Distances measure the nearest glove vertex to the carried surface. All 34 in-hand snapshots cleared the triangle-intersection check. The source-motion sweeps sampled the male reference from frames 63–82 and the corrected female variant from frames 53–84 in quarter-frame steps. The two frame ranges cover different parts of the animation. Reported asset discrepancies measure rigid worn vertices against the carried model and can include details present only on one mesh.

The reviewed fits ship in `SFSE/Plugins/SuitProtocol/HelmetFits/60-vanilla-reviewed.json`. The seven model pairs still under review are retained in `authoring/helmet-grips/vanilla-carry-candidates.json` for the optional Studio test overlay.
