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

Actor Function EquipAndreja() Global
    Actor andreja = Game.GetForm(0x59A9) as Actor
    andreja.MoveTo(Game.GetPlayer())
    andreja.EquipItem(Game.GetForm(0x104632), false, true)
    andreja.EquipItem(Game.GetForm(0x2452A1), false, true)
    andreja.EquipItem(Game.GetForm(0x104631), false, true)
    return andreja
EndFunction

Function FollowAndreja() Global
    SQ_FollowersScript.GetScript().SQ_Companions.SetRoleActive(EquipAndreja(), false)
EndFunction

; Enroll a second active follower without replacing the main companion.
Function AddPartyFollower() Global
    SQ_FollowersScript.GetScript().SetRoleActive(EquipAndreja(), false)
EndFunction

Function RemovePartyFollower() Global
    SQ_FollowersScript.GetScript().SetRoleInactive(Game.GetForm(0x59A9) as Actor, false)
EndFunction

Function DismissAndreja() Global
    SQ_FollowersScript.GetScript().SQ_Companions.SetRoleInactive(Game.GetForm(0x59A9) as Actor, false)
EndFunction

; In-game evidence from the mod's loaded master and the game's own follower API.
Function TraceParty() Global
    SQ_FollowersScript followers = SQ_FollowersScript.GetScript()
    Actor sarah = Game.GetForm(0x5986) as Actor
    Actor andreja = Game.GetForm(0x59A9) as Actor
    bool installed = Game.IsPluginInstalled("Aurie_TheGangsAllHere.esm")
    Actor[] active = followers.GetFollowers(true, false)
    Debug.Trace("[SuitPartyTest] TGAH=" + installed + " active=" + active.Length + " Sarah=" + active.Find(sarah) + " Andreja=" + active.Find(andreja))
EndFunction
