#pragma once

namespace SuitProtocol
{
    // Apply once to a new, privately owned ground model on the frame drain or fit menu tick.
    void ApplyHelmetAppearance(const RE::NiPointer<RE::NiAVObject>& clone, RE::TESObjectARMO& armor,
        RE::TBO_InstanceData* instance, const RE::Actor& wearer);
}
