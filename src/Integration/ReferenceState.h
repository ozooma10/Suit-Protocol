#pragma once

#include <cstdint>

namespace SuitProtocol::ReferenceState
{
    // Engine paths behind read-only ObjectReference Papyrus natives, traced on
    // 1.16.244. Call Verified() first: each function's address and prologue
    // is checked once, and none of the others may be called when it fails.
    // Frame drain only.
    bool Verified();

    // IsLocked: GetLock(ref) (64290) then lock flag bit 0. GetLock reads
    // ExtraLock and then a shared-lock fallback.
    bool IsLocked(RE::TESObjectREFR& reference);
    // IsDoorInaccessible (118516): a door base object and form flag 0x100.
    bool IsDoorInaccessible(RE::TESObjectREFR& reference);
    // GetOpenState (118317 -> 47134): 0 none, 1 open, 2 opening, 3 closed,
    // 4 closing.
    std::int32_t GetOpenState(RE::TESObjectREFR& reference);
    // GetLinkedRef (118504 -> 44922 on the reference's extra-data list).
    RE::TESObjectREFR* GetLinkedRef(RE::TESObjectREFR& reference, RE::BGSKeyword* keyword);
    // IsInTrigger (118362): the Papyrus callback itself, which builds both
    // handles and asks the trigger tracker (69219). The VM argument is used
    // only to report a None target, which callers never pass.
    bool IsInTrigger(RE::TESObjectREFR& trigger, RE::TESObjectREFR& reference);
    // HasDirectLOS (118345 -> worker 116267) between named nodes; empty names
    // use the reference positions.
    bool HasDirectLOS(RE::TESObjectREFR& source, const RE::BSFixedString& sourceNode, RE::TESObjectREFR& target,
        const RE::BSFixedString& targetNode);
    // Is3DLoaded: the reference has a loaded 3D root.
    bool Is3DLoaded(RE::TESObjectREFR& reference);
}
