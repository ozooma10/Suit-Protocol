ScriptName SuitProtocolDepartureTest Hidden

Function Inspect(int aiDoor = 0x2B3BC7) Global
    ObjectReference exitRef = Game.GetForm(aiDoor) as ObjectReference
    Debug.Trace("[SuitDepartureTest] ref=" + exitRef + " cell=" + exitRef.GetParentCell() + " target=" + exitRef.GetTeleportCell() + " locked=" + exitRef.IsLocked() + " inaccessible=" + exitRef.IsDoorInaccessible() + " disabled=" + exitRef.IsDisabled())
    Debug.Trace("[SuitDepartureTest] door xyz=" + exitRef.GetPositionX() + "," + exitRef.GetPositionY() + "," + exitRef.GetPositionZ() + " yaw=" + exitRef.GetAngleZ())
EndFunction
