ScriptName SuitProtocolDoorTest Hidden

Function Inspect(int aiDoor) Global
    ObjectReference exitRef = Game.GetForm(aiDoor) as ObjectReference
    Debug.Trace("[SuitDoorTest] ref=" + exitRef + " cell=" + exitRef.GetParentCell() + " target=" + exitRef.GetTeleportCell() + " locked=" + exitRef.IsLocked() + " inaccessible=" + exitRef.IsDoorInaccessible() + " disabled=" + exitRef.IsDisabled())
    Debug.Trace("[SuitDoorTest] door xyz=" + exitRef.GetPositionX() + "," + exitRef.GetPositionY() + "," + exitRef.GetPositionZ() + " yaw=" + exitRef.GetAngleZ())
EndFunction
