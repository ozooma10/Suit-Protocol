ScriptName SuitProtocolFollowers Hidden

; Read-only snapshot. Native code validates the request token and resolves the
; reported reference on its frame queue. This script never changes follower AI.
Function Poll(int aiToken) Global
    SQ_FollowersScript followers = SQ_FollowersScript.GetScript()
    int[] following = new int[0]
    int[] waiting = new int[0]
    RefCollectionAlias roster
    if followers
        roster = followers.Alias_Active as RefCollectionAlias
    endif
    if roster
        Actor playerRef = Game.GetPlayer()
        Actor[] active = roster.GetArray() as Actor[]
        int i = 0
        while i < active.Length
            Actor candidate = active[i]
            if candidate && candidate != playerRef && !candidate.IsDisabled() && !candidate.IsDeleted()
                if followers.IsFollowing(candidate)
                    following.Add(candidate.GetFormID())
                elseif followers.IsWaiting(candidate)
                    waiting.Add(candidate.GetFormID())
                endif
            endif
            i += 1
        endwhile
    endif
    SuitProtocolNative.ReportFollowers(aiToken, roster != None, following, waiting)
EndFunction
