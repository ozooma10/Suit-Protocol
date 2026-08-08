# Suit Protocol helmet-route contract

Status: current dual-shipped M2/M3 contract. This document is normative for the
direct Studio route document and describes the checked-in Suit Protocol inputs and
outputs. Suit Protocol prefers the native `suitprotocol.helmet` overlay route in
`suitprotocol.routes.osf.json`; five generated scene IDs in the same file remain
the compatibility fallback. The two hand-authored scene documents are retired.

## Native overlay delivery

`authoring/helmet-route.overlay.osf.json` contains the authoritative runtime
`routes` array exported by Studio. `authoring/regenerate.ps1` merges that array
into the dual-shipped OSF document and derives its local verification sidecars.
Check mode compares the values canonically and has no external compiler dependency,
so packaging cannot silently skip route parity.

The native route has three stations: Head, Held, and Stowed. Its four directed
edges carry the same upper-body clips and semantic marks as the generated scene
set. Suit Protocol owns the three-second Held dwell as transaction policy; OSF
owns route navigation, clip playback, suspension, and prop/sound lifetimes.
Visibility changes are authored as commit marks and must be acknowledged by the
native callback. Diagnostic and stow-handoff points are ordinary marker events.
The hand prop is station-owned while Held and transition-owned on the final edge,
so it survives the zero-animation station without leaking after completion.

Head-to-Held and Held-to-Head use the `arms` mask plus native `contactPose`
metadata. OSF leaves the game-owned neck and head untouched for most of each
clip, then blends only `C_Neck`, `C_Neck1`, and `C_Head` from their captured live
local poses into the authored contact pose. A 12-frame smoothstep approach reaches
full weight two frames before the ownership handoff, remains full through two
frames after it, and smoothsteps back to exactly zero over 12 frames. This path
does no world-space targeting or IK; the normal game pose is fully restored before
the transition graph is torn down.

## Purpose

Studio owns the generic Head / Held / Stowed prop route. A Suit-owned adapter
manifest gives that route its runtime vocabulary and selects the five fallback
scenes Suit Protocol needs. The compiler combines those two inputs, plus the
temporary native-overlay bridge, into one deterministic OSF document.

This is a clean break at the old scene-ID boundary. The old seven IDs are deleted
rather than aliased. Existing cue IDs stay stable across overlay marker/commit
callbacks and fallback scene callbacks, so `Protocol::OnCue` does not change.

## Generated document envelope

The only runtime animation document is:

`Data/OSF/SuitProtocol/suitprotocol.routes.osf.json`

It has these document-level properties:

- `schema: 1`, `unlisted: true`, `camera: "none"`, `playerControl: false`, and
  `inPlace: true`.
- Document tags are `suitprotocol` and `helmet`.
- `stripActors: false`, `clearHeldItems: false`, `lockPlayer: false`, and
  `fade: false` preserve the current gameplay integration.
- One document-level role named `player`, with `mask: "upperBody"` and no
  `gender` selector.
- No `clipRoot`. Every clip reference is a normalized, Data-relative full game
  path supplied by either a transition or station-loop binding in the route
  export.
- Exactly one native overlay route and the five fallback scene IDs below. There
  are no gendered duplicates and no old-ID aliases.
- Stable serialization: fixed key order, two-space indentation, LF line endings,
  one trailing newline, and no timestamps or machine-local paths.

## Five-scene set

Scene names describe the path Suit Protocol requests, not a new persistent runtime
state. In particular, Held remains a transient presentation state in M2; the native
protocol still converges to Sealed or Unsealed.

| Scene ID | Native selection | Compiled route behavior |
|---|---|---|
| `suitprotocol.route.helmet.stowed_to_head` | Seal when no held-helmet handoff is active | Composed Stowed -> Held -> Head path. Suspend the persistent stow when the OSF prop takes over, then destroy the hand prop and reveal the equipped helmet at one ordered ownership mark. |
| `suitprotocol.route.helmet.held_to_head` | Seal after a manual-unseal hold or stand-alone hold is countermanded | Held -> Head path. The OSF prop is present from scene entry, then its destruction and the equipped-helmet reveal share one ordered ownership mark. |
| `suitprotocol.route.helmet.head_to_stowed` | Automatic/external unseal | Head -> Held -> one three-second Hold loop -> Stowed. Attach before hiding and committing, emit Held entry, begin the native stow handoff, then destroy the OSF prop one frame later. |
| `suitprotocol.route.helmet.head_to_held` | Manual-unseal compatibility ID | Same complete Head -> Held -> three-second Hold -> Stowed behavior as `head_to_stowed`; the historical ID remains stable. |
| `suitprotocol.route.helmet.hold` | Stand-alone helmet-hold gesture while already unsealed | Finite Stowed -> Held -> three-second Hold -> Stowed presentation. Suspend the persistent stow at pickup and install its native replacement before scene-prop destruction. |

Every manifest-declared finite hold stage uses `loops: 1`. An unbounded
`loops: 0` hold is outside this M2 contract.

## Semantic anchors and Suit cues

The compiler derives generic anchors from route topology. It must not contain
`suitprotocol.*` strings. The Suit adapter binds the existing opaque cue IDs to an
anchor occurrence in a particular scene/path.

| Semantic anchor | Meaning |
|---|---|
| `start` / `end` | Start or end of the selected scene stage. |
| `prop.attached` | The generated `osf.prop.attach` action has taken ownership of the scene-local prop. |
| `prop.destroyed` | The generated `osf.prop.destroy` action releases the scene-local prop. |
| `source.hidden` | Ownership event on an edge leaving `equipped-armor`; the real helmet may now be hidden. |
| `destination.shown` | Ownership event on an edge arriving at `equipped-armor`; the real helmet may now be shown. |
| `handoff.begin` | Ownership event on an edge arriving at `socket-clone`; Suit Protocol may create/reveal its persistent clone. |
| `station.entered` / `station.exiting` | Entry to or exit from the selected route station. The manifest must name the station when the path has more than one occurrence. |

The adapter bindings are:

| Scene scope | Suit cue ID | Bound anchor | Native meaning |
|---|---|---|---|
| `stowed_to_head`, `held_to_head` | `suitprotocol.stow.suspend` | `prop.attached` | Hide (or idempotently keep hidden) the persistent stow only once the animated prop exists. |
| `stowed_to_head`, `held_to_head` | `suitprotocol.audio.seal` | `destination.shown(head)` | Preserve the seal feedback namespace beside the anchored sound lane. |
| `stowed_to_head`, `held_to_head` | `suitprotocol.helmet.show_head` | `destination.shown(head)` | Show the real equipped helmet. |
| `stowed_to_head`, `held_to_head` | `suitprotocol.transition.commit` | `destination.shown(head)` | Commit the native transaction to Sealed. |
| `head_to_stowed`, `head_to_held` | `suitprotocol.audio.unseal` | `source.hidden(head)` | Preserve the unseal feedback namespace beside the anchored sound lane. |
| `head_to_stowed`, `head_to_held` | `suitprotocol.helmet.hide_head` | `source.hidden(head)` | Hide the real equipped helmet only after the OSF attach action at this mark. |
| `head_to_stowed`, `head_to_held` | `suitprotocol.transition.commit` | `source.hidden(head)` | Commit the native transaction to Unsealed. |
| `head_to_stowed`, `head_to_held`, `hold` | `suitprotocol.hold.enter` | `station.entered(held)` | Mark that the active finite presentation has reached Held for diagnostics and countermand policy. |
| `head_to_stowed`, `head_to_held`, `hold` | `suitprotocol.stow.handoff` | `handoff.begin(stowed)` | Install the profiled native persistent stow before the OSF scene prop is destroyed. |

`prop.attached` and `prop.destroyed` normally produce action-lane entries rather
than Suit cues. At a shared numeric mark, OSF executes the action lane before the cue
lane. Head -> Held therefore creates the hand prop before the same-frame commit hides
the equipped helmet. The carrier remains exactly registered to the equipped socket
through frame 27, covering the renderer's delayed hide without an empty frame.

Held -> Head requests the equipped helmet at frame 56 and keeps the registered hand
prop through frame 58. The destroy mark fires after the frame-58 pose so cleanup
completes before the carrier departs at frame 59. Both directions intentionally allow
a brief coincident overlap instead of trying to predict the renderer update frame.

Each required cue appears once per applicable scene occurrence. Reusing a cue ID in
different scenes is intentional; duplicating it within the same anchor occurrence is
an error.

The four helmet ownership stages also bind one listener-relative sound at the same
semantic anchor as the matching audio cue. Seal stages use
`Sound/OSF/SuitProtocol/seal.wav`; unseal stages use
`Sound/OSF/SuitProtocol/unseal.wav`. The compiler emits these as OSF `sound` lanes,
so OSF decodes the loose WAV and posts it through the game's Wwise external-source
path before dispatching the same-mark cue. The cue remains available to native
consumers and is not itself responsible for playback.

## Canonical timing

Clip metadata is validated against integer frame duration before exact frame marks
are emitted:

```text
durationFrames = round(durationSeconds * fps)
atFrame        = authoredFrame
```

Frames are zero-based authored marks. No normalized-time rounding is used in the
generated OSF document.

The destroy frame is derived, not independently authored:

```text
destroyFrame = eventFrame + holdFrames
```

The compiler rejects a final ownership edge when destruction would fall outside the
clip. The v10 Stowed exit uses `holdFrames: 1`, ensuring the persistent replacement is
installed one frame before destruction. The Head arrival uses `holdFrames: 2`: reveal
at frame 56, exact registered overlap through frame 58, then post-pose destruction
before the frame-59 carrier departure.

## Contract invariants

The generated result is invalid unless all of these hold:

1. Route paths are continuous: each edge's destination is the next edge's source,
   and every referenced station and transition exists exactly once.
2. Every stage-selected transition or station loop has a bound clip with a
   non-empty normalized game path, a finite positive duration, and
   `durationFrames >= 1`. A transition used only as a station loop's lifecycle
   exit does not need its own clip binding.
3. The document contains exactly the five IDs above, one `player` role, the
   `upperBody` mask, no gender selector, and no `clipRoot`.
4. `osf.prop.attach` uses the route's role and prop ID, an `equippedArmor` source
   with the route's keyword fallbacks, the destination carrier node and three-number
   position/rotation arrays, and a finite scale in `(0, 10]`.
5. Every Head-exit attach mark equals the `source.hidden(head)` mark. OSF's
   action-before-commit ordering ensures a replacement exists before the hide request.
6. A Stowed-arrival prop destroy follows the cue that installs its persistent
   replacement by at least one exact animation frame. A Head-arrival prop destroy is
   three frames after reveal and one frame after the exact registration window.
7. `carryPropForward` suppresses the first stage's destroy and emits a stage-2
   attach at `0.0`. The prop ID and payload remain identical across the boundary.
8. `suitprotocol.transition.commit` shares the exact visibility/ownership mark and is
   emitted once. Presentation overlap never moves transaction ownership.
9. All holds are finite (`loops: 1`), player control remains disabled, and the
   document-level no-strip/no-clear/no-lock/no-fade policy is preserved.
10. Serialization is deterministic. Recompiling identical route export and manifest
    bytes produces identical contract and verification sidecars.

The route's `edgeBlends` remain authored data but are not emitted by the M2 scene
compiler. Suit Protocol continues to request `blendIn = 0.25`; changing that is a
separate contract decision.

## Manifest boundary

The checked-in `authoring/helmet-route.export.json` is generic Studio output. It
owns:

- the route definition/version and saved route;
- Head/Held/Stowed ownership topology and station sockets;
- transition and station-loop clip bindings, game paths, durations, and optional
  hashes;
- authored `eventFrame`, `holdFrames`, `edgeBlends`, optional `contactPose`, role, prop ID, equipped-armor
  keywords, and Suit handoff hold/settle timings.

Definition version 10 declares the Held station loop as
`{exitTransitionId: "held-to-stowed", defaultDurationFrames: 90}` and binds it to
the dedicated three-second `helmet_hold.af`. All four route edges also have direct
normal-speed clip bindings, giving the route five physical animation assets total.

The checked-in `authoring/helmet-route.manifest.json` is the Suit adapter. It owns:

- the five Suit scene IDs and their ordered path/stage composition;
- opaque Suit cue-ID to semantic-anchor bindings;
- `loopStationId` on finite Held stages whose animation comes from the Held
  station loop rather than the lifecycle exit transition;
- `mask: "rightArm"` on those Held loop stages, leaving the document-level
  `upperBody` mask in force for every transition clip;
- `carryPropForward` where a prop crosses a stage boundary.

### Normative manifest shape

The B2 compiler consumes this version-1, strict-JSON shape. Field names and stage
mapping are part of the contract; Suit Protocol checks in the values below as
`authoring/helmet-route.manifest.json`.

```json
{
  "schemaVersion": 1,
  "kind": "prop-route-compile-manifest",
  "document": {
    "schema": 1,
    "name": "Suit Protocol - Helmet Routes",
    "unlisted": true,
    "stripActors": false,
    "clearHeldItems": false,
    "lockPlayer": false,
    "fade": false,
    "camera": "none",
    "inPlace": true,
    "roles": [
      {
        "name": "player",
        "mask": "upperBody"
      }
    ]
  },
  "scenes": [
    {
      "id": "suitprotocol.route.helmet.stowed_to_head",
      "name": "Suit Protocol - Stowed to Head",
      "tags": ["suitprotocol", "helmet", "seal"],
      "playerControl": false,
      "stages": [
        {
          "transitionId": "held-to-head",
          "path": ["stowed-to-held", "held-to-head"],
          "attachOverride": {
            "frame": 10,
            "notes": "The shipped equip clip represents the composed stowed-to-head path; frame 10 preserves the existing stow-to-OSF pickup mark."
          },
          "cues": [
            {
              "id": "suitprotocol.stow.suspend",
              "anchor": {"kind": "prop.attached"}
            },
            {
              "id": "suitprotocol.helmet.show_head",
              "anchor": {"kind": "destination.shown", "stationId": "head"}
            },
            {
              "id": "suitprotocol.transition.commit",
              "anchor": {"kind": "destination.shown", "stationId": "head"}
            },
            {
              "id": "suitprotocol.audio.seal",
              "anchor": {"kind": "destination.shown", "stationId": "head"}
            }
          ],
          "sounds": [
            {
              "spec": "Sound/OSF/SuitProtocol/seal.wav",
              "role": "player",
              "emitter": "listener",
              "anchor": {"kind": "destination.shown", "stationId": "head"}
            }
          ]
        }
      ]
    },
    {
      "id": "suitprotocol.route.helmet.held_to_head",
      "name": "Suit Protocol - Held to Head",
      "tags": ["suitprotocol", "helmet", "seal", "hold", "manual"],
      "playerControl": false,
      "stages": [
        {
          "transitionId": "held-to-head",
          "path": ["held-to-head"],
          "cues": [
            {
              "id": "suitprotocol.stow.suspend",
              "anchor": {"kind": "prop.attached"}
            },
            {
              "id": "suitprotocol.helmet.show_head",
              "anchor": {"kind": "destination.shown", "stationId": "head"}
            },
            {
              "id": "suitprotocol.transition.commit",
              "anchor": {"kind": "destination.shown", "stationId": "head"}
            },
            {
              "id": "suitprotocol.audio.seal",
              "anchor": {"kind": "destination.shown", "stationId": "head"}
            }
          ],
          "sounds": [
            {
              "spec": "Sound/OSF/SuitProtocol/seal.wav",
              "role": "player",
              "emitter": "listener",
              "anchor": {"kind": "destination.shown", "stationId": "head"}
            }
          ]
        }
      ]
    },
    {
      "id": "suitprotocol.route.helmet.head_to_stowed",
      "name": "Suit Protocol - Head to Stowed",
      "tags": ["suitprotocol", "helmet", "unseal"],
      "playerControl": false,
      "stages": [
        {
          "transitionId": "head-to-held",
          "path": ["head-to-held", "held-to-stowed"],
          "eventRemap": {
            "transitionId": "held-to-stowed",
            "frame": 89,
            "notes": "The shipped unequip clip represents the composed head-to-stowed path; frame 89 preserves the existing OSF-to-native stow handoff mark."
          },
          "cues": [
            {
              "id": "suitprotocol.audio.unseal",
              "anchor": {"kind": "source.hidden", "stationId": "head"}
            },
            {
              "id": "suitprotocol.helmet.hide_head",
              "anchor": {"kind": "source.hidden", "stationId": "head"}
            },
            {
              "id": "suitprotocol.transition.commit",
              "anchor": {"kind": "source.hidden", "stationId": "head"}
            },
            {
              "id": "suitprotocol.stow.handoff",
              "anchor": {"kind": "handoff.begin", "stationId": "stowed"}
            }
          ],
          "sounds": [
            {
              "spec": "Sound/OSF/SuitProtocol/unseal.wav",
              "role": "player",
              "emitter": "listener",
              "anchor": {"kind": "source.hidden", "stationId": "head"}
            }
          ]
        }
      ]
    },
    {
      "id": "suitprotocol.route.helmet.head_to_held",
      "name": "Suit Protocol - Head to Held",
      "tags": ["suitprotocol", "helmet", "unseal", "hold", "manual"],
      "playerControl": false,
      "stages": [
        {
          "transitionId": "head-to-held",
          "path": ["head-to-held"],
          "carryPropForward": true,
          "cues": [
            {
              "id": "suitprotocol.audio.unseal",
              "anchor": {"kind": "source.hidden", "stationId": "head"}
            },
            {
              "id": "suitprotocol.helmet.hide_head",
              "anchor": {"kind": "source.hidden", "stationId": "head"}
            },
            {
              "id": "suitprotocol.transition.commit",
              "anchor": {"kind": "source.hidden", "stationId": "head"}
            }
          ],
          "sounds": [
            {
              "spec": "Sound/OSF/SuitProtocol/unseal.wav",
              "role": "player",
              "emitter": "listener",
              "anchor": {"kind": "source.hidden", "stationId": "head"}
            }
          ]
        },
        {
          "transitionId": "held-to-stowed",
          "loopStationId": "held",
          "mask": "rightArm",
          "path": ["held-to-stowed"],
          "loops": 1,
          "cues": [
            {
              "id": "suitprotocol.hold.enter",
              "anchor": {"kind": "station.entered", "stationId": "held"}
            },
            {
              "id": "suitprotocol.stow.resume",
              "anchor": {"kind": "handoff.begin", "stationId": "stowed"}
            }
          ]
        }
      ]
    },
    {
      "id": "suitprotocol.route.helmet.hold",
      "name": "Suit Protocol - Hold Helmet",
      "tags": ["suitprotocol", "helmet", "hold", "gesture"],
      "playerControl": false,
      "stages": [
        {
          "transitionId": "held-to-stowed",
          "loopStationId": "held",
          "mask": "rightArm",
          "path": ["held-to-stowed"],
          "loops": 1,
          "cues": [
            {
              "id": "suitprotocol.hold.stow.resume",
              "anchor": {"kind": "handoff.begin", "stationId": "stowed"}
            }
          ]
        }
      ]
    }
  ]
}
```

`transitionId` supplies the stage's base ownership-event frame and identifies the
base edge in `path`. By default it also selects the transition's bound clip.
`loopStationId` is an optional, mutually exclusive clip-source override: it selects
that station's `loop.clipId` while leaving `transitionId` responsible for the
finite exit event, cues, and destroy timing. The selected loop's
`exitTransitionId` must equal `transitionId`, and the path must start at the loop
station. This is how both finite Held presentations use the Held loop without
pretending that the loop is the Held -> Stowed transition clip.

`path` is the continuous ordered lifecycle topology represented by the stage; it
always contains `transitionId`. A one-edge stage repeats the transition ID in both
fields on purpose. This keeps lifecycle and clip selection explicit while allowing
the two existing clips that already represent composed paths to remain single OSF
stages. A definition transition with `clipMode: "topology"` can appear in such a
path but cannot be selected as the stage's base clip source.

An anchor reference has this closed shape:

```text
{ "kind": <anchor-kind>, "stationId"?: <route-station-id> }
```

`stationId` is required for `source.hidden`, `destination.shown`,
`handoff.begin`, `station.entered`, and `station.exiting`; it is forbidden for
`start`, `end`, `prop.attached`, and `prop.destroyed`. The compiler resolves every
reference to exactly one occurrence in that stage or reports a named problem.

`attachOverride` changes only the generated attach/action anchor for its stage.
`eventRemap` changes the ownership event of the named non-base transition within a
composed path; all topology-derived anchors for that event move together. Both
objects require an integer in-range `frame` and non-empty `notes`.

`carryPropForward: true` is legal only when the stage ends at a carrier station and
the next stage starts at that same carrier station. It suppresses the first stage's
destroy and generates an identical-prop attach at frame 0 of the following stage.
It does not transfer ownership to Suit Protocol or reuse the persistent stow clone.

`mask` is optional and copied into that stage's object-form clip. It must name a
known OSF route mask; omission inherits the document role mask. `loops` is copied
to the OSF stage and is otherwise omitted. The version-1 manifest accepts only
`loops: 1` for these finite hold stages. Unknown manifest fields are errors so
misspelled adapter data cannot silently disappear.

An optional `sounds` array uses the same semantic `anchor` shape as `cues`. Each
entry requires a normalized Data-relative audio `spec`; `role` may name the route
role and `emitter` may be `listener` or `role`. Duplicate identical sounds at the
same anchor, unresolved anchors, unsupported file types, and mismatched roles are
compile errors.

### Stage emission rules

For each manifest stage, the compiler resolves the clip through either the base
transition binding or, when `loopStationId` is present, the selected station's loop
binding. The base transition still supplies the event frame. The emitted clip is
always the object form
`{"file": <full-game-path>, "sec": <duration-seconds>}`; the compiler does not
fall back to a filename, `clipRoot`, or guessed duration.

Anchor/action/sound resolution is deterministic:

1. The base transition's ownership event uses its authored `eventFrame`, including
   when a station loop supplies the stage clip. The compiler validates that frame
   against the selected clip's duration and that the station loop declares the base
   transition as its exit. A named
   `eventRemap` supplies the event frame for the one non-base transition in a
   compressed path. An unreferenced non-base carrier-entry may instead contribute
   only path continuity plus the `attachOverride`; no implicit proportional remap is
   allowed.
2. A stage whose path starts at a carrier station emits `osf.prop.attach` at `0.0`.
   A path that enters a carrier emits it at that edge's event frame, or at
   `attachOverride.frame` when present. In both cases `prop.attached` resolves to the
   actual attach mark.
3. The attach payload is derived entirely from route data: route role/prop ID,
   equipped-armor keyword source, carrier bone/socket transform, and scale. Even a
   Stowed-origin scene clones the equipped armor visual; it never asks OSF to own or
   clone Suit Protocol's persistent stow object.
4. `source.hidden`, `destination.shown`, and `handoff.begin` resolve at the matching
   topology event. `station.exiting` and destination `station.entered` resolve at
   that same event. The source station of a stage also has a `station.entered`
   occurrence at numeric `0.0`, which is how stage 2 of `head_to_held` emits
   `suitprotocol.hold.enter`.
5. `start` emits the OSF lifecycle anchor `"enter"`; `end` emits `"end"`.
   `prop.destroyed` resolves to the generated numeric destroy mark. Other authored
   route anchors use the canonical numeric frame formula.
6. A final transition to Head or Stowed derives destroy from that transition's
   event plus its `holdFrames`. With `carryPropForward`, the intermediate stage emits
   no destroy and the next stage re-attaches the same scene-local prop at `0.0` before
   any cue at that mark.
7. Sound and cue entries are emitted in manifest order. OSF's fixed same-mark lane
   order is action, camera, sound, cue, so the helmet visual changes, the Wwise
   external-source post, and the semantic feedback cue remain deterministic.

The compiler owns mechanics: anchor derivation, action and sound payload
construction, fraction conversion, destroy-overlap derivation, path validation,
and deterministic serialization. It must not know Suit scene IDs, cue IDs, sound
filenames, profile filenames, or old gender routing.

## Profile and release boundaries

Compilation produces these verification artifacts:

- `authoring/generated/scene-ids.json`, used to prove C++/settings defaults match
  the generated scene set;
- `authoring/generated/profiles-default.json`, containing only the route-derived
  `default.handoffAttachment`, `default.handoffHoldMs`, and
  `default.handoffSettleMs` values.

The compiler never overwrites
`dist/SFSE/Plugins/SuitProtocol/profiles.json`. Its
`default.stowAttachment`, every per-form profile, comments, and hot-reload-friendly
format remain hand-tuned runtime configuration. Suit Protocol compares the three
route-derived `default.handoff*` values through the production JSONC parser and
deliberately does not compare or regenerate `stowAttachment`.

The authoring export, adapter manifest, generator scripts, and verification sidecars
remain repository inputs and are not release payload. The release allowlist carries
the generated `suitprotocol.routes.osf.json`, settings/profiles, clips, seal/unseal
WAVs, credits, native binary, and Papyrus API. It does not carry the two deleted
scene documents.

## Validation gates

The generated contract remains shippable only while all of these gates pass:

1. OSF Animation registry fixtures must accept the document envelope, full clip
   paths, `upperBody` mask, cue/action lanes, equipped-armor prop source, three-value
   transforms, scale, lifecycle anchors, two-stage carry-over shape, and `loops: 1`.
   Companion fixtures must reject a bad mask, zero scale, malformed source, and a
   numeric `at` outside `[0, 1)`.
2. Studio unit tests must cover every anchor rule, path continuity, missing clip
   metadata, transition and station-loop clip selection, loop/exit mismatch,
   exact-frame placement, destroy ordering, carry-over, manifest validation,
   and byte-for-byte deterministic output. Studio's compact golden
   fixture and Suit Protocol's full production export/manifest compile to identical
   contract bytes.
3. `authoring/regenerate.ps1 -Check` must report no diff. Packaging runs this local
   check by default and can skip it only through the explicit `-SkipRouteParity` flag.
4. Suit Protocol tests must parse the generated document and sweep all five scenes:
   IDs match `scene-ids.json` and the five settings defaults; no gender field exists;
   required holds use `loops: 1`; the carry-over boundary is pinned; Stowed replacement
   cues precede destruction; Head arrival schedules destruction at frame 58 after the
   frame-56 reveal; and every Head-exit attach equals its hide/commit mark.
5. Suit Protocol tests must parse the shipped JSONC profile with the production
   parser and compare only the route-derived `default.handoff*` values against
   `profiles-default.json`.
6. Release packaging must stage and strictly parse only
   `suitprotocol.routes.osf.json`, remove both old scene filenames from its allowlist,
   and still verify the final archive entry-for-entry.

These are static contract gates, not runtime proof. The offline numeric comparison is
recorded in `BEHAVIORAL-PARITY.md`; its two-profile in-game seal, unseal, transient
hold, handoff, countermand, interruption, and save/load sign-off remains pending.
