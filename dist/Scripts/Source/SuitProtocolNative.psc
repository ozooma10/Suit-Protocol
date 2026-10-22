ScriptName SuitProtocolNative Native Hidden

; Target: false = UNSEALED, true = SEALED
; Reason: 0 unsafe, 1 manual, 2 combat, 3 external policy, 4 automatic safe area, 5 cosmetic, 6 anticipated exposure
; Priority: 10 very-low, 20 low, 30 medium, 40 medium-high, 50 high, 60 critical
; Style: 0 full, 1 instant, 2 adaptive
bool Function RequestState(bool abSealed, int aiReason = 3, int aiPriority = 30, int aiStyle = 0) Global Native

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
