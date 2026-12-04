ScriptName SuitProtocolFollowerEvents extends Actor Hidden

; Native binds one instance to the player. Event arguments are hints only:
; the frame drain reads the current roster before changing its selection.
Guard WatchGuard ProtectsFunctionLogic
int watchToken
RefCollectionAlias activeFollowers
ActorValue followerStateAV
Actor[] watchedFollowers

Function Subscribe(int aiToken)
    LockGuard WatchGuard
        if SuitProtocolNative.IsFollowerWatchCurrent(aiToken)
            UnregisterForAllEvents()
            watchToken = 0
            watchedFollowers = new Actor[0]
            activeFollowers = None
            followerStateAV = None
            if aiToken > 0
                SQ_FollowersScript followers = SQ_FollowersScript.GetScript()
                if followers
                    activeFollowers = followers.Alias_Active as RefCollectionAlias
                    followerStateAV = followers.FollowerState
                endif
                if activeFollowers && followerStateAV && RegisterForRemoteEvent(activeFollowers, "OnAliasChanged")
                    watchToken = aiToken
                    RefreshWatchedActors()
                    ReportWatch(true)
                endif
            endif
        endif
    EndLockGuard
EndFunction

Function ReportWatch(bool abReady)
    int[] ids = new int[0]
    int i = 0
    while i < watchedFollowers.Length
        if watchedFollowers[i]
            ids.Add(watchedFollowers[i].GetFormID())
        endif
        i += 1
    endwhile
    SuitProtocolNative.ReportFollowerWatch(watchToken, abReady, ids)
EndFunction

; Called under WatchGuard so a late notification always uses the current roster.
Function RefreshWatchedActors()
    Actor[] current = activeFollowers.GetArray() as Actor[]
    int i = 0
    while i < watchedFollowers.Length
        Actor old = watchedFollowers[i]
        if old && (!current || current.Find(old) < 0)
            UnregisterForActorValueChangedEvent(old, followerStateAV)
            UnregisterForRemoteEvent(old, "OnLoad")
            UnregisterForRemoteEvent(old, "OnUnload")
        endif
        i += 1
    endwhile
    i = 0
    while i < current.Length
        Actor member = current[i]
        if member && (!watchedFollowers || watchedFollowers.Find(member) < 0)
            RegisterForActorValueChangedEvent(member, followerStateAV)
            RegisterForRemoteEvent(member, "OnLoad")
            RegisterForRemoteEvent(member, "OnUnload")
        endif
        i += 1
    endwhile
    watchedFollowers = current
EndFunction

Event RefCollectionAlias.OnAliasChanged(RefCollectionAlias akSender, ObjectReference akObject, bool abRemove)
    LockGuard WatchGuard
        if akSender == activeFollowers && watchToken > 0 && SuitProtocolNative.IsFollowerWatchCurrent(watchToken)
            RefreshWatchedActors()
            ReportWatch(false)
        endif
    EndLockGuard
EndEvent

Event OnActorValueChanged(ObjectReference akObject, ActorValue akValue)
    LockGuard WatchGuard
        if watchedFollowers && watchedFollowers.Find(akObject as Actor) >= 0 && akValue == followerStateAV && watchToken > 0 && SuitProtocolNative.IsFollowerWatchCurrent(watchToken)
            ; Vanilla COM_CoraHandlerQuestScript renews this after each change.
            RegisterForActorValueChangedEvent(akObject, followerStateAV)
            ReportWatch(false)
        endif
    EndLockGuard
EndEvent

Event ObjectReference.OnLoad(ObjectReference akSender)
    LockGuard WatchGuard
        if watchedFollowers && watchedFollowers.Find(akSender as Actor) >= 0 && watchToken > 0
            ReportWatch(false)
        endif
    EndLockGuard
EndEvent

Event ObjectReference.OnUnload(ObjectReference akSender)
    LockGuard WatchGuard
        if watchedFollowers && watchedFollowers.Find(akSender as Actor) >= 0 && watchToken > 0
            ReportWatch(false)
        endif
    EndLockGuard
EndEvent
