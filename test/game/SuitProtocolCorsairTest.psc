ScriptName SuitProtocolCorsairTest Hidden

; Disposable harness save only. Keep one stack so EquipItem is unambiguous.
Function Equip(bool white) Global
    Actor player = Game.GetPlayer()
    Armor helmet = Game.GetFormFromFile(0x66829, "Starfield.esm") as Armor
    ObjectMod skin = Game.GetFormFromFile(0x932, "kine_spacesuit_pirate.esm") as ObjectMod
    if !helmet || !skin
        Debug.Trace("[SuitCorsairTest] missing Corsair or White OMOD")
        return
    endif
    int count = player.GetItemCount(helmet)
    if count > 0
        player.UnequipItem(helmet)
        player.RemoveItem(helmet, count, true)
    endif
    player.AddItem(helmet, 1, true)
    if white && !player.AttachModToInventoryItem(helmet, skin)
        Debug.Trace("[SuitCorsairTest] could not attach " + skin)
        return
    endif
    player.EquipItem(helmet, false, true)
    Debug.Trace("[SuitCorsairTest] white=" + white + " skin=" + skin + " count=" + player.GetItemCount(helmet))
EndFunction
