ScriptName SuitProtocolShipTest Hidden

; Read-only survey and controlled placement in a disposable background fixture.
Function Sample() Global
    Actor p = Game.GetPlayer()
    SpaceshipReference ship = Game.GetPlayerHomeSpaceShip()
    Debug.Trace("[SuitShipTest] cell=" + p.GetParentCell() + " currentShip=" + p.GetCurrentShipRef() + " home=" + ship + " furniture=" + p.GetFurnitureUsing())
    if ship
        Debug.Trace("[SuitShipTest] landed=" + ship.IsLanded() + " docked=" + ship.IsDocked() + " inSpace=" + ship.IsInSpaceEx() + " cell=" + ship.GetParentCell())
        ObjectReference[] doors = ship.GetExteriorLoadDoors()
        int i = 0
        while i < doors.Length
            ObjectReference doorRef = doors[i]
            Debug.Trace("[SuitShipTest] exterior[" + i + "]=" + doorRef + " base=" + doorRef.GetBaseObject() + " cell=" + doorRef.GetParentCell() + " teleport=" + doorRef.GetTeleportCell() + " pos=" + doorRef.X + "," + doorRef.Y + "," + doorRef.Z)
            i += 1
        endwhile
    endif
    SuitProtocolNative.DebugDumpProtocol()
    Actor companion = Game.GetForm(0x5986) as Actor
    Debug.Trace("[SuitShipCompanion] cell=" + companion.GetParentCell() + " ship=" + companion.GetCurrentShipRef() + " loaded=" + companion.Is3DLoaded() + " furniture=" + companion.GetFurnitureUsing())
    Debug.Trace("[SuitShipCompanionBody] sitState=" + companion.GetSitState() + " inScene=" + companion.IsInScene() + " weaponDrawn=" + companion.IsWeaponDrawn() + " inCombat=" + companion.IsInCombat() + " pos=" + companion.X + "," + companion.Y + "," + companion.Z)
    SuitProtocolNative.DebugDumpCompanion()
EndFunction

Function DockingDoors() Global
    SQ_PlayerShipScript ships = Game.GetForm(0x174A2) as SQ_PlayerShipScript
    int i = 0
    while i < ships.PlayerShipDockingPortDoors.GetCount()
        ObjectReference doorRef = ships.PlayerShipDockingPortDoors.GetAt(i)
        Debug.Trace("[SuitDockingDoor] index=" + i + " ref=" + doorRef + " base=" + doorRef.GetBaseObject() + " cell=" + doorRef.GetParentCell() + " pos=" + doorRef.X + "," + doorRef.Y + "," + doorRef.Z)
        i += 1
    endwhile
    Debug.Trace("[SuitDockingDoor] count=" + i)
EndFunction

Function OwnedShips() Global
    SpaceshipReference[] ships = Game.GetPlayerOwnedShips()
    int i = 0
    while i < ships.Length
        Debug.Trace("[SuitOwnedShip] index=" + i + " ship=" + ships[i] + " base=" + ships[i].GetBaseObject() + " cell=" + ships[i].GetParentCell())
        i += 1
    endwhile
    Debug.Trace("[SuitOwnedShip] count=" + ships.Length)
EndFunction

Function PlaceCompanion() Global
    Actor companion = Game.GetForm(0x5986) as Actor
    companion.Enable(false)
    companion.SetRestrained(false)
    companion.MoveTo(Game.GetPlayer(), 1.0, 0.0, 0.0)
    Utility.Wait(2.0)
    Sample()
EndFunction

Function Board() Global
    SpaceshipReference ship = Game.GetPlayerHomeSpaceShip()
    if ship && ship.IsLanded()
        ObjectReference[] doors = ship.GetExteriorLoadDoors()
        if doors.Length == 1 && doors[0]
            Game.GetPlayer().MoveTo(doors[0], 0.0, 2.0, 0.0)
            Utility.Wait(2.0)
            doors[0].Activate(Game.GetPlayer())
        endif
    endif
    Utility.Wait(4.0)
    Sample()
EndFunction
