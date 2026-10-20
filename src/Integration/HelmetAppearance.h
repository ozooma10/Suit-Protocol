#pragma once

namespace SuitProtocol
{
    // OSF frame drain only, on a privately owned ground-model clone. Replays
    // the engine's model and equipped-instance material swaps, in that order.
    bool ApplyHelmetAppearance(RE::NiAVObject* clone, RE::TESObjectARMO* armor, RE::TBO_InstanceData* instance);
}
