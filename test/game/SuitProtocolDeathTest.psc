ScriptName SuitProtocolDeathTest Hidden

; Read-only observations for the disposable player fixture.
Function WatchDeath() Global
    Actor p = Game.GetPlayer()
    int remaining = 100
    Debug.Trace("[SuitDeathTest] watching dead=" + p.IsDead())
    while remaining > 0 && !p.IsDead()
        Utility.Wait(0.1)
        remaining -= 1
    endwhile
    Debug.Trace("[SuitDeathTest] observed dead=" + p.IsDead())
EndFunction

Function Sample() Global
    Actor p = Game.GetPlayer()
    ConditionForm visibility = Game.GetForm(0x000BEA53) as ConditionForm
    Debug.Trace("[SuitDeathTest] dead=" + p.IsDead() + " equipped=" + p.IsEquipped(Game.GetForm(0x001E2B17)) + " shown=" + visibility.IsTrue(p) + " state=" + SuitProtocolNative.GetHelmetState() + " location=" + SuitProtocolNative.GetHelmetLocation())
EndFunction
