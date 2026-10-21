ScriptName SuitProtocolDeparture Hidden

; Read-only door access check. Native code revalidates aim, cell, deadline
; and token on its frame queue before using the result.
Function Poll(int aiToken, int aiCell, int aiDoor) Global
    ObjectReference exitRef = Game.GetForm(aiDoor) as ObjectReference
    bool accessible = false
    if exitRef && !exitRef.IsDeleted() && !exitRef.IsDisabled() && !exitRef.IsLocked() && !exitRef.IsDoorInaccessible()
        Cell sourceCell = exitRef.GetParentCell()
        if sourceCell && sourceCell.GetFormID() == aiCell
            accessible = true
        endif
    endif
    SuitProtocolNative.ReportDeparture(aiToken, aiCell, aiDoor, accessible)
EndFunction
