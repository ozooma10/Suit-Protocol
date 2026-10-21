ScriptName SuitProtocolNative Native Hidden

; Target: false = UNSEALED, true = SEALED
; Reason: 0 unsafe, 1 manual, 2 combat, 3 external policy, 4 automatic safe area, 5 cosmetic, 6 anticipated exposure
; Priority: 10 very-low, 20 low, 30 medium, 40 medium-high, 50 high, 60 critical
; Style: 0 full, 1 quick, 2 instant, 3 adaptive
bool Function RequestState(bool abSealed, int aiReason = 3, int aiPriority = 30, int aiStyle = 0) Global Native

bool Function ToggleManual() Global Native
; Advanced diagnostic: isolate the native helmet-hold pose; call again to stop.
bool Function ToggleHelmetHold() Global Native
Function SetEnvironmentUnsafe(bool abUnsafe) Global Native
; Environment: 0 release to automatic classifier, 1 explicit breathable, 2 explicit exposed
Function SetEnvironmentState(int aiEnvironment) Global Native

; Reason: 0 movement, 1 hit, 2 combat, 3 weapon, 4 cell, 5 equipment, 6 loading, 7 external scene, 8 menu, 9 dialogue, 10 furniture
Function Interrupt(int aiReason, bool abForceDesired = false) Global Native
Function ForceReconciliation() Global Native

; Persistent-stow diagnostics. Results and failure reasons are written to Suit Protocol.log.
bool Function DebugStowProxy() Global Native
bool Function DebugClearProxies() Global Native
Function DebugDumpHelmet() Global Native

; Transaction, environment, policy, and availability snapshot in Suit Protocol.log.
Function DebugDumpProtocol() Global Native

; Per-frame cost summary (per-zone totals, worst frame breakdown) in
; Suit Protocol.log, then resets the counters so the next dump covers a
; fresh measurement window. Frames whose cost exceeds 4 ms are also logged
; the moment they happen as "[Perf] slow frame".
Function DebugDumpPerf() Global Native

; 0 unsealed, 1 sealing, 2 sealed, 3 unsealing, 4 reconciling
int Function GetPhase() Global Native

; Opt-in one-companion prototype. aiActorFormID is the actor reference, not its base.
; Returns command acceptance only; inspect DebugDumpCompanion/logs for completion.
; Start with a loaded human wearing a fitted helmet. Explicit bindings stay manual.
bool Function DebugBindCompanion(int aiActorFormID) Global Native
bool Function DebugRequestCompanionState(int aiActorFormID, bool abSealed) Global Native
Function DebugReleaseCompanion(int aiActorFormID) Global Native
Function DebugDumpCompanion() Global Native

; Internal read-only follower snapshot: 0 none, 1 following, 2 waiting, 3 unavailable.
; Only a current native-issued request token is accepted.
Function ReportFollower(int aiToken, int aiActorFormID, int aiState) Global Native

; Internal read-only door access reply; native-issued token required.
Function ReportDeparture(int aiToken, int aiCell, int aiDoor, bool abAccessible) Global Native

; Internal read-only vanilla airlock snapshot; native-issued token required.
Function ReportAirlock(int aiToken, int aiCell, int aiVolume, int aiOutsideDoor, int aiInsideState, int aiOutsideState, bool abInChamber, int aiCompanion) Global Native
