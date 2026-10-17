ScriptName SuitProtocolAcceptance Hidden

; Test-only background commands. Stage only in the disposable harness mod.
Function DrawWeapon() Global
    Game.GetPlayer().DrawWeapon()
EndFunction

Function HolsterWeapon() Global
    Game.GetPlayer().SheatheWeapon()
EndFunction

int Function BeginOtherScene() Global
    Actor[] actors = new Actor[1]
    actors[0] = Game.GetPlayer()
    return OSF.StartScene(actors, "solo")
EndFunction

bool Function EndOtherScene() Global
    return OSF.StopSceneForActor(Game.GetPlayer())
EndFunction
