#include "Integration/CompanionApparel.h"

namespace SuitProtocol
{
    bool RefreshCompanionApparel(RE::Actor& actor)
    {
        // The engine's own callers compute the five apparel visibility bits,
        // store them in the process data, then apply them to the actor's worn
        // objects.
        auto* process = actor.currentProcess;
        auto* middleHigh = process ? process->middleHigh : nullptr;
        if (!middleHigh) return false;
        const auto before = middleHigh->apparelVisibilityMask;

        const auto mask = actor.ComputeApparelVisibilityMask();
        // Only expedite the helmet/headwear handoff (bits 1 and 4). Leave full
        // outfit changes to vanilla: eagerly publishing their mask produced
        // missing suit geometry after load/rebind in the Sarah regression.
        constexpr std::uint32_t kHelmetAndHeadwear = 0x12;
        if (((before ^ mask) & ~kHelmetAndHeadwear) != 0) {
            REX::DEBUG("[Apparel {:08X}] outfit mask {:#x} -> {:#x} left to vanilla", actor.formID, before, mask);
            return true;
        }
        // The retained actor and its process belong to this frame drain. Recheck
        // process identity after native condition evaluation before the write.
        if (actor.currentProcess != process || process->middleHigh != middleHigh) return false;
        middleHigh->apparelVisibilityMask = mask;
        actor.ApplyApparelVisibility();
        REX::DEBUG("[Apparel {:08X}] refreshed native visibility mask {:#x} -> {:#x}", actor.formID, before, mask);
        return true;
    }
}
