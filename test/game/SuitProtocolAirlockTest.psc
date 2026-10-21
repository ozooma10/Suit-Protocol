ScriptName SuitProtocolAirlockTest Hidden

; Disposable fixture only; never shipped with the mod.
Function Sample(int aiVolume = 0) Global
    Actor p = Game.GetPlayer()
    ObjectReference v = Game.GetForm(aiVolume) as ObjectReference
    if !v
        v = Game.FindClosestReferenceOfTypeFromRef(Game.GetForm(0x46611), p, 30.0)
    endif
    ObjectReference innerDoor
    ObjectReference outerDoor
    if v
        innerDoor = v.GetLinkedRef(Game.GetForm(0x46615) as Keyword)
        outerDoor = v.GetLinkedRef(Game.GetForm(0x46616) as Keyword)
    endif
    Debug.Trace("[SuitAirlockTest] cell=" + p.GetParentCell() + " position=" + p.X + "," + p.Y + "," + p.Z + " volume=" + v + " insideKeyword=" + p.HasKeyword(Game.GetForm(0x46614) as Keyword))
    Debug.Trace("[SuitAirlockTest] nearest=" + Game.FindClosestReferenceOfTypeFromRef(Game.GetForm(0x46611), p, 12.0))
    if v && innerDoor && outerDoor
        Debug.Trace("[SuitAirlockTest] chamber=" + v.GetFormID() + " occupied=" + v.IsInTrigger(p) + " inner=" + innerDoor.GetFormID() + " state=" + innerDoor.GetOpenState() + " outer=" + outerDoor.GetFormID() + " state=" + outerDoor.GetOpenState())
        Debug.Trace("[SuitAirlockTest] loaded=" + v.Is3DLoaded() + " locked=" + outerDoor.IsLocked() + " inaccessible=" + outerDoor.IsDoorInaccessible())
    endif
    SuitProtocolNative.DebugDumpProtocol()
    Actor sarah = Game.GetForm(0x5986) as Actor
    if v && sarah && !sarah.IsDisabled()
        Debug.Trace("[SuitAirlockCompanion] occupied=" + v.IsInTrigger(sarah) + " insideKeyword=" + sarah.HasKeyword(Game.GetForm(0x46614) as Keyword) + " position=" + sarah.X + "," + sarah.Y + "," + sarah.Z)
    endif
    SuitProtocolNative.DebugDumpCompanion()
EndFunction

Function PlaceCompanion(bool abInChamber = true) Global
    Actor sarah = Game.GetForm(0x5986) as Actor
    ObjectReference chamber = Game.GetForm(0x3DB4) as ObjectReference
    sarah.Enable(false)
    sarah.SetRestrained(true)
    ; Prevent follower pathing from operating doors during the controlled test.
    ; This does not change the vanilla following/waiting role.
    float offsetY = 0.0
    if !abInChamber
        offsetY = 5.0
    endif
    sarah.MoveTo(chamber, 0.6, offsetY, 0.0)
    Utility.Wait(1.0)
    Sample(0x3DB4)
EndFunction

Function Enter(int aiVolume) Global
    Actor p = Game.GetPlayer()
    ObjectReference v = Game.GetForm(aiVolume) as ObjectReference
    if v
        p.MoveTo(v)
        Utility.Wait(2.0)
        Sample(aiVolume)
    endif
EndFunction

Function ActivateDoor(int aiDoor) Global
    ObjectReference doorRef = Game.GetForm(aiDoor) as ObjectReference
    if doorRef
        doorRef.Activate(Game.GetPlayer())
        Debug.Trace("[SuitAirlockTest] activated=" + aiDoor)
    endif
EndFunction
