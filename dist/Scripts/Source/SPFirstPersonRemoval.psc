ScriptName SPFirstPersonRemoval Native Hidden

; Suit Protocol owns the token. 0 = obsolete world, 1 = playing,
; 2 = cancelled in this world and still responsible for visual cleanup.
int Function PlaybackState(int token) Global Native
Function ReportPhase(int token, int phase) Global Native

bool Function Ready(Actor p, Cell origin, int token) Global
    return PlaybackState(token) == 1 && p.GetParentCell() == origin && p.GetAnimationVariableBool("bIsFirstPerson") && p.GetSitState() == 0 && !p.IsWeaponDrawn() && !p.IsSneaking() && p.GetAnimationVariableFloat("Speed") < 0.05
EndFunction

bool Function WaitForMark(Actor p, Cell origin, int token, float deadline) Global
    while Ready(p, origin, token)
        float remaining = deadline - Utility.GetCurrentRealTime()
        if remaining <= 0
            return true
        elseif remaining > 0.08
            remaining = 0.08
        endif
        Utility.Wait(remaining)
    endwhile
    Debug.Trace("[SPFirstPerson] interrupted state=" + PlaybackState(token) + " firstPerson=" + p.GetAnimationVariableBool("bIsFirstPerson") + " speed=" + p.GetAnimationVariableFloat("Speed"))
    return false
EndFunction

Function Play(int token) Global
    PlayMotion(token, false)
EndFunction

Function Equip(int token) Global
    PlayMotion(token, true)
EndFunction

bool Function RemoveFromHead(Actor p, Cell origin, int token, float start) Global
    if !WaitForMark(p, origin, token, start + 2.10)
        return false
    endif
    Debug.ExecuteConsole("player.RecvAnimEvent \"AnimObjDraw\" \"SPConstellationHandProp\"")
    ReportPhase(token, 2)
    if !WaitForMark(p, origin, token, start + 5.20)
        return false
    endif
    Debug.ExecuteConsole("player.RecvAnimEvent \"AnimObjUnequip\" \"SPConstellationHandProp\"")
    ReportPhase(token, 3)
    return true
EndFunction

bool Function EquipFromHip(Actor p, Cell origin, int token, float start) Global
    if !WaitForMark(p, origin, token, start + 0.50)
        return false
    endif
    Debug.ExecuteConsole("player.RecvAnimEvent \"AnimObjDraw\" \"SPConstellationHandProp\"")
    ReportPhase(token, 2) ; Suspend the hip copy while the arms lift the prop.
    if !WaitForMark(p, origin, token, start + 3.17)
        return false
    endif
    Debug.ExecuteConsole("player.RecvAnimEvent \"AnimObjUnequip\" \"SPConstellationHandProp\"")
    ReportPhase(token, 3) ; Seat the worn helmet at route frame 95.
    return true
EndFunction

Function PlayMotion(int token, bool equipping) Global
    Actor p = Game.GetPlayer()
    Cell origin = p.GetParentCell()
    int clipID = 0x800
    if equipping
        clipID = 0x804
    endif
    Idle clip = Game.GetFormFromFile(clipID, "SuitProtocolFirstPerson.esm") as Idle
    Idle stopClip = Game.GetFormFromFile(0x801, "SuitProtocolFirstPerson.esm") as Idle
    if !clip || !stopClip || !Ready(p, origin, token) || p.GetAnimationVariableBool("AnimObjActive")
        Debug.Trace("[SPFirstPerson] idle prerequisites failed")
        ReportPhase(token, -1)
        return
    endif

    Debug.ExecuteConsole("player.RecvAnimEvent \"AnimObjLoad\" \"SPConstellationHandProp\"")
    float start = Utility.GetCurrentRealTime()
    bool played = p.PlayIdle(clip)
    Debug.Trace("[SPFirstPerson] PlayIdle accepted=" + played)
    bool completed = false
    if played
        ReportPhase(token, 1)
        if equipping
            completed = EquipFromHip(p, origin, token, start)
        else
            completed = RemoveFromHead(p, origin, token, start)
        endif
        if completed
            float duration = 5.47
            if equipping
                duration = 6.27
            endif
            completed = WaitForMark(p, origin, token, start + duration)
        endif
    endif
    ; A restored save can resume this stack. Its player belongs to a new world.
    if PlaybackState(token) == 0
        return
    endif
    if completed
        ReportPhase(token, 4)
    else
        Debug.ExecuteConsole("player.RecvAnimEvent \"AnimObjUnequip\" \"SPConstellationHandProp\"")
        if played && p.GetParentCell() == origin && p.GetAnimationVariableBool("bIsFirstPerson")
            p.PlayIdle(stopClip)
            ; Keep ownership through the graph blend before admitting the reverse idle.
            float deadline = Utility.GetCurrentRealTime() + 1.0
            while PlaybackState(token) == 2 && p.GetAnimationVariableBool("AnimObjActive") && Utility.GetCurrentRealTime() < deadline
                Utility.Wait(0.03)
            endwhile
        endif
        ReportPhase(token, -1)
    endif
EndFunction
