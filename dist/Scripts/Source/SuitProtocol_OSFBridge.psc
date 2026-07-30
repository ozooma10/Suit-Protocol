ScriptName SuitProtocol_OSFBridge Hidden

Function Initialize() Global
    if OSF.IsReady()
        ; OSF clears callback registrations when the loaded world is replaced, so
        ; native load reconciliation invokes this once for each loaded world.
        OSF.RegisterSceneCallbackStatic("SuitProtocol_OSFBridge", "OnSceneEvent", 0, OSF.EVENT_CUE() + OSF.EVENT_SCENE_END())
    endif
EndFunction

Function OnSceneEvent(OSFTypes:SceneEvent akEvent) Global
    SuitProtocolNative.OnOSFEvent(akEvent.sceneHandle, akEvent.eventType, akEvent.cue, akEvent.result)
EndFunction

