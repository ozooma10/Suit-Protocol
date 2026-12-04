ScriptName SuitProtocolNative Native Hidden

; Target: false = UNSEALED, true = SEALED
; Kind, weakest to strongest: 0 automatic (vanilla decision), 1 exposure (seal only),
; 2 manual (player choice). Invalid input returns false.
; abInstant swaps without a scene.
bool Function RequestState(bool abSealed, int aiKind = 2, bool abInstant = false) Global Native

bool Function ToggleManual() Global Native
; Advanced diagnostic: isolate the native helmet-hold pose; call again to stop.
bool Function ToggleHelmetHold() Global Native
; Environment: 0 release to automatic classifier, 1 explicit breathable, 2 explicit exposed
Function SetEnvironmentState(int aiEnvironment) Global Native

Function ForceReconciliation() Global Native

; Helmet diagnostics. Results and failure reasons are written to Suit Protocol.log.
Function DebugDumpHelmet() Global Native

; Transaction, environment, policy, and availability snapshot in Suit Protocol.log.
Function DebugDumpProtocol() Global Native

; Per-frame cost summary (per-zone totals, worst frame breakdown) in
; Suit Protocol.log, then resets the counters so the next dump covers a
; fresh measurement window. Frames whose cost exceeds 4 ms are also logged
; the moment they happen as "[Perf] slow frame".
Function DebugDumpPerf() Global Native

; Explicit companion controls. aiActorFormID is the actor reference, not its base.
; Returns command acceptance only; inspect DebugDumpCompanion/logs for completion.
; Start with a loaded human wearing a fitted helmet. Explicit bindings stay manual.
bool Function DebugBindCompanion(int aiActorFormID) Global Native
bool Function DebugRequestCompanionState(int aiActorFormID, bool abSealed) Global Native
Function DebugReleaseCompanion(int aiActorFormID) Global Native
Function DebugDumpCompanion() Global Native

; Internal read-only roster. Each reply replaces the complete snapshot.
; Only a current native-issued request token is accepted.
Function ReportFollowers(int aiToken, bool abAvailable, int[] aiFollowing, int[] aiWaiting) Global Native

; Internal event subscription generation. Zero disarms the player listener.
bool Function IsFollowerWatchCurrent(int aiToken) Global Native
Function ReportFollowerWatch(int aiToken, bool abReady, int[] aiWatchedActors) Global Native

; Internal read-only door access reply; native-issued token required.
Function ReportDeparture(int aiToken, int aiCell, int aiDoor, bool abAccessible) Global Native

; Internal read-only vanilla airlock snapshot; native-issued token required.
Function ReportAirlock(int aiToken, int aiCell, int aiVolume, int aiOutsideDoor, int aiInsideState, int aiOutsideState, bool abInChamber, int[] aiCompanions) Global Native
