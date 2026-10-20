ScriptName HelmetVariantFixture Hidden

; Test-only observation. Stage only in the owned disposable harness output mod.
Function RecordSex(string label) Global
    string logName = "SuitProtocolHelmetFixture"
    Debug.OpenUserLog(logName)
    Debug.TraceUser(logName, label + " playerSex=" + Game.GetPlayer().GetLeveledActorBase().GetSex())
    Debug.CloseUserLog(logName)
EndFunction
