ScriptName SuitProtocolFollowerEvents extends Actor Hidden

; Native binds one instance to the player. Event arguments are hints only:
; the frame drain reads the current roster before changing its selection.
Guard WatchGuard ProtectsFunctionLogic
int watchToken
SQ_CompanionsScript companions
RefCollectionAlias activeFollowers
ActorValue followerStateAV
Actor watched

Function Subscribe(int aiToken)
    LockGuard WatchGuard
        if SuitProtocolNative.IsFollowerWatchCurrent(aiToken)
            UnregisterForAllEvents()
            watchToken = 0
            watched = None
            companions = None
            activeFollowers = None
            followerStateAV = None
            if aiToken > 0
                SQ_FollowersScript followers = SQ_FollowersScript.GetScript()
                if followers
                    companions = followers.SQ_Companions
                    activeFollowers = followers.Alias_Active as RefCollectionAlias
                    followerStateAV = followers.FollowerState
                endif
                if companions && activeFollowers && followerStateAV && RegisterForRemoteEvent(activeFollowers, "OnAliasChanged")
                    RegisterForCustomEvent(companions, "ActiveCompanionChanged")
                    watchToken = aiToken
                    RefreshWatchedActor()
                    ReportWatch(true)
                endif
            endif
        endif
    EndLockGuard
EndFunction

Function ReportWatch(bool abReady)
    int actorID = 0
    if watched
        actorID = watched.GetFormID()
    endif
    SuitProtocolNative.ReportFollowerWatch(watchToken, abReady, actorID)
EndFunction

; Called under WatchGuard. Re-read the alias so out-of-order notifications
; cannot restore an actor that vanilla already replaced.
Function RefreshWatchedActor()
    Actor current = companions.GetActiveActor()
    if current != watched
        if watched
            UnregisterForActorValueChangedEvent(watched, followerStateAV)
            UnregisterForRemoteEvent(watched, "OnLoad")
            UnregisterForRemoteEvent(watched, "OnUnload")
        endif
        watched = current
        if watched
            RegisterForActorValueChangedEvent(watched, followerStateAV)
            RegisterForRemoteEvent(watched, "OnLoad")
            RegisterForRemoteEvent(watched, "OnUnload")
        endif
    endif
EndFunction

Event SQ_CompanionsScript.ActiveCompanionChanged(SQ_CompanionsScript akSender, Var[] akArgs)
    LockGuard WatchGuard
        if akSender == companions && watchToken > 0 && SuitProtocolNative.IsFollowerWatchCurrent(watchToken)
            RefreshWatchedActor()
            ReportWatch(false)
        endif
    EndLockGuard
EndEvent

Event RefCollectionAlias.OnAliasChanged(RefCollectionAlias akSender, ObjectReference akObject, bool abRemove)
    LockGuard WatchGuard
        if akSender == activeFollowers && watchToken > 0 && SuitProtocolNative.IsFollowerWatchCurrent(watchToken)
            RefreshWatchedActor()
            ReportWatch(false)
        endif
    EndLockGuard
EndEvent

Event OnActorValueChanged(ObjectReference akObject, ActorValue akValue)
    LockGuard WatchGuard
        if akObject == watched && akValue == followerStateAV && watchToken > 0 && SuitProtocolNative.IsFollowerWatchCurrent(watchToken)
            ; Vanilla COM_CoraHandlerQuestScript renews this after each change.
            RegisterForActorValueChangedEvent(watched, followerStateAV)
            ReportWatch(false)
        endif
    EndLockGuard
EndEvent

Event ObjectReference.OnLoad(ObjectReference akSender)
    LockGuard WatchGuard
        if akSender == watched && watchToken > 0
            ReportWatch(false)
        endif
    EndLockGuard
EndEvent

Event ObjectReference.OnUnload(ObjectReference akSender)
    LockGuard WatchGuard
        if akSender == watched && watchToken > 0
            ReportWatch(false)
        endif
    EndLockGuard
EndEvent
