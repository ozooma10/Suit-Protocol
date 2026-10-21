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
    SuitProtocolNative.DebugDumpCompanion()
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
