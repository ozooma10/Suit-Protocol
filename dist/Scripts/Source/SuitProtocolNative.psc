ScriptName SuitProtocolNative Native Hidden

; Target: false = UNSEALED, true = SEALED
; Kind: 0 automatic, 1 manual. Invalid input returns false.
; abInstant swaps without a scene.
bool Function RequestState(bool abSealed, int aiKind = 1, bool abInstant = false) Global Native

bool Function ToggleManual() Global Native
bool Function ToggleHelmetHold() Global Native
Function ForceReconciliation() Global Native

; Helmet state of the player (akActor = None) or a follower Suit Protocol is handling.
; State: 0 off, 1 putting on, 2 on, 3 taking off.
; Location: 0 head, 1 hand, 2 hip.
; Both return -1 when Suit Protocol is not handling a helmet for that actor: no helmet,
; a suit with a built-in helmet, a suit Starfield is hiding, or just after a save loads.
int Function GetHelmetState(Actor akActor = None) Global Native
int Function GetHelmetLocation(Actor akActor = None) Global Native
; True only while the helmet is on and settled (state 2).
bool Function IsHelmetOn(Actor akActor = None) Global Native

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
