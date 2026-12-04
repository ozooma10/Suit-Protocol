ScriptName SPFirstPersonRemoval Native Hidden

; Suit Protocol owns the token. 0 = obsolete world, 1 = playing,
; 2 = cancelled in this world and still responsible for visual cleanup.
int Function PlaybackState(int token) Global Native
float Function PlaybackElapsed(int token) Global Native
Function ReportPhase(int token, int phase) Global Native

bool Function Ready(Actor p, Cell origin, int token) Global
    return PlaybackState(token) == 1 && p.GetParentCell() == origin && p.GetAnimationVariableBool("bIsFirstPerson") && p.GetSitState() == 0 && !p.IsWeaponDrawn() && !p.IsSneaking() && p.GetAnimationVariableFloat("Speed") < 0.05
EndFunction

bool Function WaitForMark(Actor p, Cell origin, int token, int frame) Global
    float deadline = frame / 30.0
    while Ready(p, origin, token)
        float elapsed = PlaybackElapsed(token)
        if elapsed < 0
            return false
        endif
        float remaining = deadline - elapsed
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

bool Function RemoveFromHead(Actor p, Cell origin, int token) Global
    if !WaitForMark(p, origin, token, 21)
        return false
    endif
    Debug.ExecuteConsole("player.RecvAnimEvent \"AnimObjDraw\" \"SPConstellationHandProp\"")
    ReportPhase(token, 2)
    if !WaitForMark(p, origin, token, 114)
        return false
    endif
    Debug.ExecuteConsole("player.RecvAnimEvent \"AnimObjUnequip\" \"SPConstellationHandProp\"")
    ReportPhase(token, 3)
    return true
EndFunction

bool Function EquipFromHip(Actor p, Cell origin, int token) Global
    ; The trimmed lift starts with the helmet already in hand.
    if PlaybackState(token) != 1 || p.GetParentCell() != origin
        return false
    endif
    Debug.ExecuteConsole("player.RecvAnimEvent \"AnimObjDraw\" \"SPConstellationHandProp\"")
    ReportPhase(token, 2) ; Suspend the hip copy while the arms lift the prop.
    if !WaitForMark(p, origin, token, 53)
        return false
    endif
    Debug.ExecuteConsole("player.RecvAnimEvent \"AnimObjUnequip\" \"SPConstellationHandProp\"")
    ReportPhase(token, 3) ; Seat the worn helmet.
    return true
EndFunction

Function TrackMotion(int token, bool equipping, Actor p, Cell origin, Idle stopClip) Global
    if PlaybackState(token) == 0
        return
    endif
    bool completed = false
    bool loaded = false
    if PlaybackState(token) == 1
        ReportPhase(token, 1)
        Debug.ExecuteConsole("player.RecvAnimEvent \"AnimObjLoad\" \"SPConstellationHandProp\"")
        loaded = true
        if equipping
            completed = EquipFromHip(p, origin, token)
        else
            completed = RemoveFromHead(p, origin, token)
        endif
        if completed
            int lastFrame = 122
            if equipping
                lastFrame = 146
            endif
            completed = WaitForMark(p, origin, token, lastFrame)
        endif
    endif
    ; A restored save can resume this stack. Its player belongs to a new world.
    if PlaybackState(token) == 0
        return
    endif
    if completed
        ReportPhase(token, 4)
    else
        if loaded
            Debug.ExecuteConsole("player.RecvAnimEvent \"AnimObjUnequip\" \"SPConstellationHandProp\"")
        endif
        if p.GetParentCell() == origin && p.GetAnimationVariableBool("bIsFirstPerson")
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
