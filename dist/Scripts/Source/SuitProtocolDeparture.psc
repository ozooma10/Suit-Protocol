ScriptName SuitProtocolDeparture Hidden

; Read-only destination discovery. Native code revalidates aim, cell, deadline
; and token on its frame queue before using the result.
Function Poll(int aiToken, int aiCell, int aiDoor) Global
    ObjectReference exitRef = Game.GetForm(aiDoor) as ObjectReference
    int destination = 0
    if exitRef && !exitRef.IsDeleted() && !exitRef.IsDisabled() && !exitRef.IsLocked() && !exitRef.IsDoorInaccessible()
        Cell sourceCell = exitRef.GetParentCell()
        if sourceCell && sourceCell.GetFormID() == aiCell
            Cell targetCell = exitRef.GetTeleportCell()
            if targetCell
                destination = targetCell.GetFormID()
            endif
        endif
    endif
    SuitProtocolNative.ReportDeparture(aiToken, aiCell, aiDoor, destination)
EndFunction
