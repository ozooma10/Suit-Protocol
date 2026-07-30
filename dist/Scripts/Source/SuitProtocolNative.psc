ScriptName SuitProtocolNative Native Hidden

; Target: false = UNSEALED, true = SEALED
; Reason: 0 unsafe, 1 manual, 2 combat, 3 external policy, 4 automatic safe area, 5 cosmetic
; Priority: 10 very-low, 20 low, 30 medium, 40 medium-high, 50 high, 60 critical
; Style: 0 full, 1 quick, 2 instant
bool Function RequestState(bool abSealed, int aiReason = 3, int aiPriority = 30, int aiStyle = 0) Global Native

bool Function ToggleManual() Global Native
Function SetEnvironmentUnsafe(bool abUnsafe) Global Native

; Called only by SuitProtocol_OSFBridge.
Function OnOSFEvent(int aiHandle, int aiEventType, string asCue, int aiResult) Global Native

; Reason: 0 movement, 1 hit, 2 combat, 3 weapon, 4 cell, 5 equipment, 6 loading, 7 external scene
Function Interrupt(int aiReason, bool abForceDesired = false) Global Native
Function ForceReconciliation() Global Native

; Proxy feasibility-spike commands. Results and failure reasons are written to Suit Protocol.log.
bool Function DebugShowHandProxy() Global Native
bool Function DebugStowProxy() Global Native
bool Function DebugClearProxies() Global Native
Function DebugDumpHelmet() Global Native

; 0 unsealed, 1 sealing, 2 sealed, 3 unsealing, 4 reconciling
int Function GetPhase() Global Native
