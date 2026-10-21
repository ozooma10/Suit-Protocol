ScriptName SuitProtocolDeparture Hidden

; Read-only door access and obstruction check. Direct LOS is geometric and
; does not require targeting or detection-based sight. Native code revalidates
; the approach, cell, deadline and token on its frame queue before use.
Function Poll(int aiToken, int aiCell, int aiDoor) Global
    ObjectReference exitRef = Game.GetForm(aiDoor) as ObjectReference
    Actor playerRef = Game.GetPlayer()
    bool accessible = false
    if exitRef && !exitRef.IsDeleted() && !exitRef.IsDisabled() && !exitRef.IsLocked() && !exitRef.IsDoorInaccessible()
        Cell sourceCell = exitRef.GetParentCell()
        if playerRef && sourceCell && sourceCell.GetFormID() == aiCell && playerRef.GetParentCell() == sourceCell
            ; Door origins can be inside the threshold/floor. Use the authored
            ; interaction point so the geometric ray reaches the door face.
            ; Missing nodes fall back to reference origins in the engine.
            accessible = playerRef.HasDirectLOS(exitRef, "C_Head", "LookAtNode")
        endif
    endif
    SuitProtocolNative.ReportDeparture(aiToken, aiCell, aiDoor, accessible)
EndFunction
