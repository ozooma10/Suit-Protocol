ScriptName SuitProtocolFollowerTest Hidden

; Disposable save only. Exercise vanilla's real role and command APIs.
Function FollowSarah() Global
    SQ_FollowersScript followers = SQ_FollowersScript.GetScript()
    Actor sarah = Game.GetForm(0x5986) as Actor
    followers.SQ_Companions.SetRoleActive(sarah, false)
EndFunction

Function WaitSarah() Global
    SQ_FollowersScript.GetScript().CommandWait(Game.GetForm(0x5986) as Actor)
EndFunction

Function ResumeSarah() Global
    SQ_FollowersScript.GetScript().CommandFollow(Game.GetForm(0x5986) as Actor)
EndFunction

Function DismissSarah() Global
    SQ_FollowersScript followers = SQ_FollowersScript.GetScript()
    followers.SQ_Companions.SetRoleInactive(Game.GetForm(0x5986) as Actor, false)
EndFunction
