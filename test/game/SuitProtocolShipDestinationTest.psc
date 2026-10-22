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

; Asp_Cruiser_C_Taiyo_Orca_Narwhal_Template, read from Starfield.esm.
; Use the quest's actual landing marker, not the cockpit's exit destination.
Function CreateNarwhal() Global
    SQ_PlayerShipScript ships = Game.GetForm(0x174A2) as SQ_PlayerShipScript
    if !ships
        return
    endif
    ObjectReference marker = ships.PlayerShipLandingMarker.GetRef()
    SpaceshipReference previous = Game.GetPlayerHomeSpaceShip()
    Debug.Trace("[SuitShipDestination] Narwhal landingMarker=" + marker)
    if marker && previous && previous.IsLanded() && !previous.IsDocked()
        ; Vacate the old hull before replacing it: vanilla cannot disable an
        ; occupied ship and its new-home notice pauses the setup. Loading the
        ; landing area also resolves the generated exterior door's world cell.
        Game.GetPlayer().MoveTo(marker, 20.0, 0.0, 0.0)
        int attempts = 0
        while Game.GetPlayer().GetCurrentShipRef() && attempts < 20
            Utility.Wait(0.5)
            attempts += 1
        endwhile
        if Game.GetPlayer().GetCurrentShipRef()
            Debug.Trace("[SuitShipDestination] Narwhal rejected: player still aboard")
            return
        endif
        previous.Disable()
        if !previous.IsDisabled()
            Debug.Trace("[SuitShipDestination] Narwhal rejected: old hull still enabled")
            return
        endif
        SpaceshipReference spawned = marker.PlaceShipAtMe(Game.GetForm(0xF3076), 4, false, true, true, false)
        if spawned
            ships.AddPlayerOwnedShip(spawned)
            ships.ResetHomeShip(spawned)
            ships.debugMovePlayerShip(spawned, marker)
            Utility.Wait(5.0)
            ObjectReference[] doors = spawned.GetExteriorLoadDoors()
            if doors.Length == 1 && doors[0]
                ; The generated template hatch starts locked. This is solely
                ; the new disposable hull, never an existing quest ship.
                doors[0].Lock(false)
            endif
            Debug.Trace("[SuitShipDestination] createdNarwhal=" + spawned + " marker=" + marker)
        endif
    endif
    Utility.Wait(5.0)
    SuitProtocolShipTest.OwnedShips()
    SuitProtocolShipTest.Sample()
EndFunction

; Preserve the currently selected hull; DebugCreateHomeShipLanded resets Frontier.
Function LandCurrentHomeNewAtlantis() Global
    SQ_PlayerShipScript ships = Game.GetForm(0x174A2) as SQ_PlayerShipScript
    SpaceshipReference home = Game.GetPlayerHomeSpaceShip()
    ObjectReference marker = Game.GetForm(0x23605) as ObjectReference
    if ships && home && marker
        ships.debugMovePlayerShip(home, marker)
        Debug.Trace("[SuitShipDestination] landedCurrentHome=" + home + " marker=" + marker)
    endif
    Utility.Wait(5.0)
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
