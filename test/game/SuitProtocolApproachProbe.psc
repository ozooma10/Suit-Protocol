ScriptName SuitProtocolApproachProbe Hidden

Function Clearance(int aiDoor) Global
    Actor p = Game.GetPlayer()
    ObjectReference d = Game.GetForm(aiDoor) as ObjectReference
    Debug.Trace("[SuitDoorPoint] node=" + d.HasNode("LookAtNode") + " clear=" + p.HasDirectLOS(d, "C_Head", "LookAtNode"))
EndFunction

; A real static wall in the disposable fixture. The runner retains the returned
; form ID, disables/deletes only that reference, and never saves this fixture.
Function Wall(float ax, float ay, float az, float aYaw) Global
    ; StnIntDividerXlWallMid01: local X 0..4 m, Y about zero, Z 0..3 m.
    ObjectReference wallRef = Game.GetPlayer().PlaceAtMe(Game.GetForm(0x16103), 1, true, true)
    wallRef.SetPosition(ax, ay, az)
    wallRef.SetAngle(0.0, 0.0, aYaw)
    wallRef.Enable(false)
    Debug.Trace("[SuitWall] form=" + wallRef.GetFormID())
EndFunction

; Keep the sampler independent of Papyrus getter/trace latency. TranslateTo
; does not drive the live player controller, so use bounded fixture positions.
Function Path(float ax0, float ay0, float ax1, float ay1, float az, float afSeconds, string asLabel, int aiDoor = 0x2B3BC7) Global
    Actor p = Game.GetPlayer()
    p.SetPosition(ax0, ay0, az)
    Utility.Wait(0.5)
    Debug.Trace("[SuitPath] start=" + asLabel)
    float started = Utility.GetCurrentRealTime()
    float fraction = 0.0
    while fraction < 1.0
        fraction = Math.Min(1.0, (Utility.GetCurrentRealTime() - started) / afSeconds)
        p.SetPosition(ax0 + (ax1 - ax0) * fraction, ay0 + (ay1 - ay0) * fraction, az)
        Utility.Wait(0.01)
    endwhile
    Debug.Trace("[SuitPath] done=" + asLabel)
    SuitProtocolDepartureTest.Sample(asLabel, aiDoor)
EndFunction
