#pragma once

namespace SuitProtocol::CockpitExit
{
    // 1.16.244 only. Call on the verified frame drain; callbacks only enqueue.
    RE::BSTEventSource<RE::TakeoffMenu_ExitShip>* Source();
    RE::NiPointer<RE::TESObjectREFR> Destination(RE::TESObjectREFR* ship);
#ifdef SUIT_PROTOCOL_TEST_HOOKS
    void TestAction(int action);
#endif
}
