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

Function FollowAndreja() Global
    Actor andreja = Game.GetForm(0x59A9) as Actor
    andreja.MoveTo(Game.GetPlayer())
    andreja.EquipItem(Game.GetForm(0x104632), false, true)
    andreja.EquipItem(Game.GetForm(0x2452A1), false, true)
    andreja.EquipItem(Game.GetForm(0x104631), false, true)
    SQ_FollowersScript.GetScript().SQ_Companions.SetRoleActive(andreja, false)
EndFunction

Function DismissAndreja() Global
    SQ_FollowersScript.GetScript().SQ_Companions.SetRoleInactive(Game.GetForm(0x59A9) as Actor, false)
EndFunction
