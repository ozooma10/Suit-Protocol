ScriptName SuitProtocolShipDestinationTest Hidden

; Private disposable fixtures only. IDs were read from the installed Starfield.esm.
; Vanilla's debug travel and docking APIs establish real ship state; no environment override.
Function LandNewAtlantis() Global
    SQ_PlayerShipScript ships = Game.GetForm(0x174A2) as SQ_PlayerShipScript
    ObjectReference marker = Game.GetForm(0x23605) as ObjectReference
    if ships && marker
        SpaceshipReference home = ships.DebugCreateHomeShipLanded(marker)
        Debug.Trace("[SuitShipDestination] NewAtlantis ship=" + home + " marker=" + marker)
    endif
    Utility.Wait(5.0)
    SuitProtocolShipTest.Sample()
EndFunction

Function DockTheEye() Global
    SQ_PlayerShipScript ships = Game.GetForm(0x174A2) as SQ_PlayerShipScript
    ObjectReference arrival = Game.GetForm(0x638EA) as ObjectReference
    SpaceshipReference station = Game.GetForm(0x12894) as SpaceshipReference
    if ships && arrival && station
        SpaceshipReference home = ships.DebugCreateHomeShipInSpace(arrival)
        Utility.Wait(5.0)
        bool docked = home.InstantDock(station)
        Debug.Trace("[SuitShipDestination] dockResult=" + docked + " ship=" + home + " station=" + station)
    endif
    Utility.Wait(5.0)
    SuitProtocolShipTest.Sample()
EndFunction
