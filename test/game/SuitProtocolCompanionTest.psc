ScriptName SuitProtocolCompanionTest Hidden

; Private acceptance fixture only. Never deployed with Suit Protocol.
; Refuse ambiguity: only one current follower wearing the Constellation helmet.
Actor Function Candidate() Global
    Actor[] followers = Game.GetPlayerFollowers()
    Actor found = None
    Form helmet = Game.GetForm(0x001E2B17)
    Form npcHelmet = Game.GetForm(0x00104632)
    int i = 0
    while i < followers.Length
        Actor follower = followers[i]
        if follower && (follower.IsEquipped(helmet) || follower.IsEquipped(npcHelmet))
            if found
                Debug.Notification("Companion test: multiple Constellation followers; no command sent.")
                return None
            endif
            found = follower
        endif
        i += 1
    endwhile
    if !found
        Debug.Notification("Companion test: no current follower wearing a Constellation helmet.")
    endif
    return found
EndFunction

bool Function Bind() Global
    Actor follower = Candidate()
    if follower
        return SuitProtocolNative.DebugBindCompanion(follower.GetFormID())
    endif
    return false
EndFunction

; Resolve the winning loaded form without equipping or inspecting its models.
Function ResolveHelmet(string pluginName, int localId) Global
    Armor helmet = Game.GetFormFromFile(localId, pluginName) as Armor
    if helmet
        Debug.Trace("[SuitColdEquip] plugin=" + pluginName + " local=" + localId + " armor=" + helmet.GetFormID())
    endif
EndFunction

; Issue both operations in one VM invocation so the harness round trip cannot warm the fit.
Function EquipAndRequestHelmet(string pluginName, int localId) Global
    Armor helmet = Game.GetFormFromFile(localId, pluginName) as Armor
    if helmet
        Game.GetPlayer().EquipItem(helmet, false, true)
        SuitProtocolNative.RequestState(true, 1, false)
    endif
EndFunction
