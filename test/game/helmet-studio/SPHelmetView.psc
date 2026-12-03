Scriptname SPHelmetView Hidden Native

Function Apply(int mode, int studioID) Global Native

Function InStudio(int mode) Global
    Form studio = Game.GetFormFromFile(0x800, "SuitProtocolHelmetStudio.esm")
    If studio && Game.GetPlayer().GetParentCell() == studio
        Apply(mode, studio.GetFormID())
    Else
        Debug.Notification("Load the Helmet Inspection Studio first.")
    EndIf
EndFunction

Function Front() Global
    InStudio(0)
EndFunction

Function Save() Global
    InStudio(1)
EndFunction

Function Restore() Global
    InStudio(2)
EndFunction

Function Start() Global
    InStudio(3)
EndFunction
