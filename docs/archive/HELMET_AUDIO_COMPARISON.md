# Helmet motion and sound comparison

Space: https://chatgpt.com/space/page_6adbb1e89f008191baf6d97154db78b0

The 2026-10-23 comparison contains all six shipped motions and the complete
pickup-to-equip and removal-to-stow routes. The two equip families retain their
distinct original MQ101 sounds. Both removal routes share the Lin-derived motion
and assembled removal foley. The original held pause is intentionally silent.

The revised removal is uniformly 8 dB louder (peak -20 to -12 dBFS). Pickup and
stow have new dry mono tracks with contact peaks at F15 and F16, starting at F0
alongside their 25-frame clips. Peak targets are -17/-16 dBFS. All snippets play
forward at original speed with 15 ms fades. Equip timing and recordings are
unchanged. Neither the native DLL nor the motion assets require rebuilding.

Reproduce with `build_removal_foley.py --stage`, `build_handling_foley.py --stage`
and `build_variation_scenes.py`. The first two accept `--sources` (the local
vanilla audition directory) and `--ffmpeg`. Use separate output directories;
the removal builder's default preserves its original audition location unless
an explicit `--output` is supplied. Current revision evidence is under
`build/helmet-handling-audio-20261023`.

`authoring/experiments/build_sound_comparison.py --ffmpeg <path>` accepts the shared AF authoring
dependency arguments and writes an ignored self-contained HTML preview. It
decodes shipped AFs, displays a simplified rig and the Constellation helmet
shell, and synchronizes dry decoded audio using an audio clock. Individual
motion and complete route choices, frame scrub, contact markers and a shared
waveform scale support comparison. Previous mode reduces removal by 8 dB and
mutes the newly added hip tracks. The preview approximates masked motion and
hip placement; live engine blends, character skinning, hair, cloth, Wwise
routing and distance attenuation remain outside its scope.

Generated HTML includes private extracted game geometry and compressed audio;
it stays under ignored build output and the user's requested private Space.
Original source hashes and clip hashes are recorded in the generated manifests.
The live reference capture below now covers both complete equip families and
their shared removal/stow route. Final subjective sound balance remains for review.

Validation: all 156 current core tests and the 15-node scene generator check
passed. Python compilation and preview JavaScript syntax checks passed. The
Space embed was saved and read back; automated local browser playback inspection
was unavailable because the browser rejected local-file navigation.

Deployment completed on October 23, 2026 at 15:42 EDT with Starfield closed and
the shared runner lock held. All five files were backed up where present, copied,
and hash-verified. The receipt and backups are under
`build/helmet-handling-audio-20261023/deployment-20261023-154247/`.
The scoped candidate preserved the installed WEM/listener equip playback and
existing ABI fields, adding only six hip-stage sound lanes alongside the three
foley files and credits. Unrelated installed files and the Animation DLL were
verified unchanged. The first attempt had stopped before copying because the
runner lock was occupied.

On October 23 at 17:12–17:13 EDT, the deployed payload was tested in a disposable
QASmoke session. Heller and Lin each completed stowed → equipped → removed →
held → stowed. Fresh protocol dumps verified stable SEALED and UNSEALED states,
no active transition or hold, and the final visible hip proxy. Both routes
completed normally. Captured process audio contains the new unstow/stow tracks
and the louder shared removal track; waveform correlation independently located
all three tracks in both recordings.

The local comparison is `build/helmet-cycle-live-20261023/Helmet-Cycles-New-Sounds.mp4`
(50 seconds, Heller first and Lin at 00:25). It uses original game audio levels,
normal playback speed, labels, and a common waveform scale. The user requested
keeping this video local, so it was not uploaded to the Space. Both takes have
zero audio discontinuities or timestamp errors. Lin has one 275 ms captured-frame
gap during the held pause, retained without interpolation. Capture evidence,
endpoint receipts, exact hashes, and raw takes remain in the same build directory.
All 36 preflight installed files and the source save/sidecar hashes were unchanged
after testing. The owned game exited normally and its four temporary MO2
directories were removed. This stationary player test does not qualify movement,
dialogue, companion behavior, interruptions, or other gear fits.
