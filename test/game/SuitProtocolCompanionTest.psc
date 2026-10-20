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
