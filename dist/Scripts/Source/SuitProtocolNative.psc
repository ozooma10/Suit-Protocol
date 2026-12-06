ScriptName SuitProtocolNative Native Hidden

; Target: false = UNSEALED, true = SEALED
; Kind: 0 automatic, 1 manual. Invalid input returns false.
; abInstant swaps without a scene.
bool Function RequestState(bool abSealed, int aiKind = 1, bool abInstant = false) Global Native

bool Function ToggleManual() Global Native
bool Function ToggleHelmetHold() Global Native
Function ForceReconciliation() Global Native

Function DebugDumpHelmet() Global Native
Function DebugDumpProtocol() Global Native
Function DebugDumpPerf() Global Native

bool Function DebugBindCompanion(int aiActorFormID) Global Native
bool Function DebugRequestCompanionState(int aiActorFormID, bool abSealed) Global Native
Function DebugReleaseCompanion(int aiActorFormID) Global Native
Function DebugDumpCompanion() Global Native

; Internal follower roster callbacks.
Function ReportFollowers(int aiToken, bool abAvailable, int[] aiFollowing, int[] aiWaiting) Global Native
bool Function IsFollowerWatchCurrent(int aiToken) Global Native
Function ReportFollowerWatch(int aiToken, bool abReady, int[] aiWatchedActors) Global Native
