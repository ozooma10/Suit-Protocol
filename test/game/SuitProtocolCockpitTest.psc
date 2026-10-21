ScriptName SuitProtocolCockpitTest Hidden Native

; Only bound by SUIT_PROTOCOL_TEST_HOOKS builds in a private test profile.
Function Dispatch(int action) Global Native

Function Sit(int furnitureID) Global
    ObjectReference seat = Game.GetForm(furnitureID) as ObjectReference
    if seat
        Debug.Trace("[SuitCockpitTest] snap=" + Game.GetPlayer().MoveToFurniture(seat))
        Utility.Wait(6.0)
        SuitProtocolShipTest.Sample()
    endif
EndFunction
