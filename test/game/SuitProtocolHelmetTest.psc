ScriptName SuitProtocolHelmetTest Hidden

; Resolve the original plugin record in the disposable test profile's load order.
Function Equip(string pluginName, int localID) Global
    Armor helmet = Game.GetFormFromFile(localID, pluginName) as Armor
    if !helmet
        Debug.Trace("[SuitHelmetTest] missing " + pluginName + " local=" + localID)
        return
    endif
    Actor player = Game.GetPlayer()
    if !player.GetItemCount(helmet)
        player.AddItem(helmet, 1, true)
    endif
    player.EquipItem(helmet, false, true)
    Debug.Trace("[SuitHelmetTest] plugin=" + pluginName + " local=" + localID + " helmet=" + helmet)
EndFunction
