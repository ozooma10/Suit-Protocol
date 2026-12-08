#include "Integration/HelmetAppearance.h"
#include "Util/FrameProfiler.h"

namespace SuitProtocol
{
    bool ApplyHelmetAppearance(RE::NiAVObject* clone, RE::TESObjectARMO* armor, RE::TBO_InstanceData* instance)
    {
        // 1.16.244: Clone3D's finalizer (A6F38C) calls this only when given a
        // requester. A null requester is required for our ground-model clones,
        // so replay this omitted step explicitly. R8 is unused. The helper
        // enumerates TESModel swaps, then instance vslot 0x78's swap array.
        // See docs/HELMET_APPEARANCE.md for static and runtime evidence.
        using Apply = void (*)(RE::NiAVObject*, RE::TESModel*, std::uintptr_t, RE::TBO_InstanceData*);
        static const REL::Relocation<Apply> apply{ REL::ID(41678) };
        if (!clone || !armor) return false;
        FrameProfiler::Scope scope{ PerfZone::MaterialSwap };
        apply(clone, &armor->worldModels[0], 0, instance);
        REX::INFO("[HelmetAppearance] applied helmet {:08X} material swaps to '{}'", armor->formID, clone->name.c_str());
        return true;
    }
}
