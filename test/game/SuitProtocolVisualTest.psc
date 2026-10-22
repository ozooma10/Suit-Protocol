ScriptName SuitProtocolVisualTest Hidden

; Private fixture only. The delay lets WGC begin before either transition.
; Normal production requests; no animation speed or environment override.
Function Pair(bool sealed, bool releaseDuringMotion = false) Global
    Actor p = Game.GetPlayer()
    Cell source = p.GetParentCell()
    Utility.Wait(1.5)
    if p.GetParentCell() != source
        Debug.Trace("[SuitVisualTest] cancelled after cell change")
        return
    endif
    SuitProtocolNative.RequestState(sealed, 1, 50, 0)
    SuitProtocolNative.DebugRequestCompanionState(0x5986, sealed)
    Debug.Trace("[SuitVisualTest] pair requested sealed=" + sealed)
    if releaseDuringMotion
        Utility.Wait(1.0)
        if p.GetParentCell() == source
            SuitProtocolNative.DebugReleaseCompanion(0x5986)
            Debug.Trace("[SuitVisualTest] companion release requested during motion")
        endif
    endif
EndFunction
