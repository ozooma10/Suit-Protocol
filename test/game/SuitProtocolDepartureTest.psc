ScriptName SuitProtocolDepartureTest Hidden

Function Inspect(int aiDoor = 0x2B3BC7) Global
    if aiDoor == 0
        aiDoor = 0x2B3BC7
    endif
    ObjectReference exitRef = Game.GetForm(aiDoor) as ObjectReference
    Debug.Trace("[SuitDepartureTest] ref=" + exitRef + " cell=" + exitRef.GetParentCell() + " target=" + exitRef.GetTeleportCell() + " locked=" + exitRef.IsLocked() + " inaccessible=" + exitRef.IsDoorInaccessible() + " disabled=" + exitRef.IsDisabled())
    Debug.Trace("[SuitDepartureTest] door xyz=" + exitRef.GetPositionX() + "," + exitRef.GetPositionY() + "," + exitRef.GetPositionZ() + " yaw=" + exitRef.GetAngleZ())
    Debug.Trace("[SuitDepartureTest] directLOS=" + Game.GetPlayer().HasDirectLOS(exitRef))
EndFunction

; Continuous position samples are needed by the directed-approach filter.
; This is fixture positioning, not a natural walking or collision test.
Function Approach(int aiDoor = 0x2B3BC7) Global
    if aiDoor == 0
        aiDoor = 0x2B3BC7
    endif
    ObjectReference exitRef = Game.GetForm(aiDoor) as ObjectReference
    Actor playerRef = Game.GetPlayer()
    float doorX = exitRef.GetPositionX()
    float doorY = exitRef.GetPositionY()
    float dx = playerRef.GetPositionX() - doorX
    float dy = playerRef.GetPositionY() - doorY
    float rangeXY = Math.sqrt(dx * dx + dy * dy)
    if rangeXY > 0.1
        dx = dx / rangeXY
        dy = dy / rangeXY
        SuitProtocolApproachProbe.Path(doorX + dx * 5.0, doorY + dy * 5.0, doorX + dx * 2.0, doorY + dy * 2.0, playerRef.GetPositionZ(), 3.5, "approach", aiDoor)
    endif
EndFunction

; Position the disposable fixture along its existing horizontal line to the
; door. Camera direction is untouched; the native nearby-door scan owns intent.
Function Position(float afMetres, int aiDoor = 0x2B3BC7) Global
    if aiDoor == 0
        aiDoor = 0x2B3BC7
    endif
    ObjectReference exitRef = Game.GetForm(aiDoor) as ObjectReference
    Actor playerRef = Game.GetPlayer()
    float dx = playerRef.GetPositionX() - exitRef.GetPositionX()
    float dy = playerRef.GetPositionY() - exitRef.GetPositionY()
    float rangeXY = Math.sqrt(dx * dx + dy * dy)
    if rangeXY > 0.1
        playerRef.SetPosition(exitRef.GetPositionX() + dx / rangeXY * afMetres, exitRef.GetPositionY() + dy / rangeXY * afMetres, playerRef.GetPositionZ())
    else
        Debug.Trace("[SuitDepartureTest] Position requires an initial point away from the door")
    endif
EndFunction

; Read back actual game positions and geometric clearance in the disposable
; fixture. Trace labels let background runners await each asynchronous result.
Function Sample(string asLabel, int aiDoor = 0x2B3BC7) Global
    if aiDoor == 0
        aiDoor = 0x2B3BC7
    endif
    Actor playerRef = Game.GetPlayer()
    ObjectReference exitRef = Game.GetForm(aiDoor) as ObjectReference
    Debug.Trace("[SuitDepartureSample] label=" + asLabel + " x=" + playerRef.GetPositionX() + " y=" + playerRef.GetPositionY() + " z=" + playerRef.GetPositionZ() + " yaw=" + playerRef.GetAngleZ() + " doorX=" + exitRef.GetPositionX() + " doorY=" + exitRef.GetPositionY() + " doorZ=" + exitRef.GetPositionZ() + " los=" + playerRef.HasDirectLOS(exitRef) + " headLOS=" + playerRef.HasDirectLOS(exitRef, "C_Head", "LookAtNode"))
EndFunction

Function Point(float ax, float ay, float az, string asLabel) Global
    Game.GetPlayer().SetPosition(ax, ay, az)
    Utility.Wait(0.3)
    Sample(asLabel)
EndFunction
