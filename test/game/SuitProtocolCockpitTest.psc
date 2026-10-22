ScriptName SuitProtocolCockpitTest Hidden Native

; Only bound by SUIT_PROTOCOL_TEST_HOOKS builds in a private test profile.
Function Dispatch(int action) Global Native

; Bounded fault timing in the private build; real roster reports resume afterward.
; Reset on save/load. Does not change vanilla follower roles or environment.
Function DelayFollowerReports(float seconds) Global Native
; Holds completion after a real release request, to exercise an asynchronous gap.
Function DelayCleanup(float seconds) Global Native

; One-shot ordering faults in the current cell, expire after 20 seconds.
; 1: inject matching activation before a denied refresh reply; 3: denied reply only.
; 2: withdraw the next uncommitted seal, cancel its OSF scene, fail that callback.
; 0 cancels. Reset on loading/world replacement; no production binding.
Function DepartureRace(int action) Global Native

; Short fixture trajectory on the verified frame drain; camera is unchanged.
; Start must be within 2 m, length <= 10 m, duration 1..10 s. Reset on load.
Function Path(float x0, float y0, float x1, float y1, float z, float seconds) Global Native

Function Sit(int furnitureID) Global
    ObjectReference seat = Game.GetForm(furnitureID) as ObjectReference
    if seat
        Debug.Trace("[SuitCockpitTest] snap=" + Game.GetPlayer().MoveToFurniture(seat))
        Utility.Wait(6.0)
        SuitProtocolShipTest.Sample()
    endif
EndFunction
