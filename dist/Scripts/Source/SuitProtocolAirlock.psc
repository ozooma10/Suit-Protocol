ScriptName SuitProtocolAirlock Hidden

; Vanilla SQ_Airlock chambers only. This adapter reads authored door links
; and trigger occupancy; it never opens a door or changes the vanilla aliases.
Function Poll(int aiToken, int aiCell, int aiActivation, int aiVolume, int[] aiCompanions) Global
    Actor playerRef = Game.GetPlayer()
    ObjectReference chamber = Game.GetForm(aiVolume) as ObjectReference
    if !chamber && aiActivation != 0
        chamber = Game.FindClosestReferenceOfTypeFromRef(Game.GetForm(0x46611), playerRef, 12.0)
    endif
    ObjectReference innerDoor
    ObjectReference outerDoor
    int innerState = 0
    int outerState = 0
    int[] companionsInChamber = new int[0]
    bool occupied = false
    if playerRef && playerRef.GetParentCell().GetFormID() == aiCell && chamber && !chamber.IsDisabled() && !chamber.IsDeleted() && chamber.Is3DLoaded() && playerRef.GetDistance(chamber) <= 20.0
        innerDoor = chamber.GetLinkedRef(Game.GetForm(0x46615) as Keyword)
        outerDoor = chamber.GetLinkedRef(Game.GetForm(0x46616) as Keyword)
        if innerDoor && outerDoor && !innerDoor.IsDisabled() && !outerDoor.IsDisabled() && !innerDoor.IsDeleted() && !outerDoor.IsDeleted()
            ; A direct activation of the authored outer door is supported.
            ; Unrelated controls, inbound requests and passers-by cannot arm it.
            if aiActivation == 0 || (outerDoor.GetFormID() == aiActivation && !outerDoor.IsLocked() && !outerDoor.IsDoorInaccessible())
                innerState = innerDoor.GetOpenState()
                outerState = outerDoor.GetOpenState()
                occupied = chamber.IsInTrigger(playerRef)
                int i = 0
                while i < aiCompanions.Length
                    Actor companionRef = Game.GetForm(aiCompanions[i]) as Actor
                    if companionRef && chamber.IsInTrigger(companionRef)
                        companionsInChamber.Add(aiCompanions[i])
                    endif
                    i += 1
                endwhile
            endif
        endif
    endif
    int volumeID = 0
    int outsideID = 0
    if innerState != 0 && outerState != 0
        volumeID = chamber.GetFormID()
        outsideID = outerDoor.GetFormID()
    endif
    SuitProtocolNative.ReportAirlock(aiToken, aiCell, volumeID, outsideID, innerState, outerState, occupied, companionsInChamber)
EndFunction
