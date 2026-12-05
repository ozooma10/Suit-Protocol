#include "Integration/HelmetModelSelection.h"


namespace SuitProtocol
{
    const RE::BGSModelMaterialSwap* ResolveHelmetWornModel(const RE::TESObjectARMA* addon, bool female)
    {
        // 1.16.244 ARMA third-person selector: female (1) uses +0xB8 only
        // when its model string is nonempty; otherwise returns male +0x90.
        // Its caller A79766 passes NPC sex. Select the actual model before
        // looking up measured geometry; never assume an _F suffix/equivalence.
        using Select = const RE::BGSModelMaterialSwap* (*)(const RE::TESObjectARMA*, std::uint32_t);
        static const REL::Relocation<Select> select{ REL::ID(61150) };
        return addon ? select(addon, female ? 1U : 0U) : nullptr;
    }
}
