ScriptName SuitProtocolFollowers Hidden

; Read-only snapshot. Native code validates the request token and resolves the
; reported reference on its frame queue. This script never changes follower AI.
Function Poll(int aiToken) Global
    SQ_FollowersScript followers = SQ_FollowersScript.GetScript()
    if !followers || !followers.SQ_Companions
        SuitProtocolNative.ReportFollower(aiToken, 0, 3)
        return
    endif
    Actor[] active = followers.GetFollowers()
    Actor found = None
    int i = 0
    while i < active.Length
        Actor candidate = active[i]
        if candidate && followers.SQ_Companions.IsCompanion(candidate, false)
            if found && candidate != found
                SuitProtocolNative.ReportFollower(aiToken, 0, 3)
                return
            endif
            found = candidate
        endif
        i += 1
    endwhile
    if !found
        SuitProtocolNative.ReportFollower(aiToken, 0, 0)
    elseif followers.IsFollowing(found)
        SuitProtocolNative.ReportFollower(aiToken, found.GetFormID(), 1)
    elseif followers.IsWaiting(found)
        SuitProtocolNative.ReportFollower(aiToken, found.GetFormID(), 2)
    else
        SuitProtocolNative.ReportFollower(aiToken, 0, 3)
    endif
EndFunction
