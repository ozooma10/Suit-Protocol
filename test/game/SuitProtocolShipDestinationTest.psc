ScriptName SuitProtocolShipDestinationTest Hidden

; A second layout in the disposable save, never an existing quest ship.
Function CreateRazorleaf() Global
    SQ_PlayerShipScript ships = Game.GetForm(0x174A2) as SQ_PlayerShipScript
    ObjectReference marker = Game.GetForm(0x23605) as ObjectReference
    SpaceshipReference spawned = marker.PlaceShipAtMe(Game.GetForm(0x2CC6C), 4, false, true, true, false)
    if spawned
        ships.AddPlayerOwnedShip(spawned)
        ships.ResetHomeShip(spawned)
        ships.debugMovePlayerShip(spawned, marker)
        Debug.Trace("[SuitShipDestination] createdRazorleaf=" + spawned)
    endif
    Utility.Wait(5.0)
    SuitProtocolShipTest.OwnedShips()
    SuitProtocolShipTest.Sample()
EndFunction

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
    DockStation(0x12894)
EndFunction

; SM020_TheDen reference in scStationTheDen, read from Starfield.esm.
Function DockTheDen() Global
    DockStation(0x2AB7CF)
EndFunction

Function DockStation(int stationID) Global
    SpaceshipReference station = Game.GetForm(stationID) as SpaceshipReference
    SpaceshipReference home = Game.GetPlayerHomeSpaceShip()
    ; A station has its own encounter, not the generic planet orbit. Loading
    ; the station interior first makes the real docking target available.
    if home && station && !home.IsDocked()
        Game.GetPlayer().MoveTo(station)
        Utility.Wait(5.0)
        home.MoveTo(station)
        Utility.Wait(5.0)
        bool docked = home.InstantDock(station)
        Debug.Trace("[SuitShipDestination] dockResult=" + docked + " ship=" + home + " station=" + station)
    endif
    Utility.Wait(5.0)
    SuitProtocolShipTest.Sample()
EndFunction
