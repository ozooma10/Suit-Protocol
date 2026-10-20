#include "Integration/HelmetModelSelection.h"

#include "Util/ModuleImage.h"

namespace SuitProtocol
{
    const RE::BGSModelMaterialSwap* ResolveHelmetWornModel(const RE::TESObjectARMA* addon, bool female)
    {
        // 1.16.244 ARMA third-person selector: female (1) uses +0xB8 only
        // when its model string is nonempty; otherwise returns male +0x90.
        // Its caller A79766 passes NPC sex. Select the actual model before
        // looking up measured geometry; never assume an _F suffix/equivalence.
        using Select = const RE::BGSModelMaterialSwap* (*)(const RE::TESObjectARMA*, std::uint32_t);
        static const auto address = REL::Relocation<std::uintptr_t>{ REL::ID(61150) }.address();
        static const bool supported = [] {
            const auto base = Util::GetStarfieldBase();
            constexpr std::array<std::uint8_t, 20> prefix{
                0x48,0x89,0x5C,0x24,0x08,0x57,0x48,0x83,0xEC,0x20,
                0x8B,0xDA,0x48,0x8B,0xF9,0x83,0xFA,0x01,0x75,0x2B };
            const bool ready = base && address == base + 0xA79790 &&
                Util::IsReadableRange(address, prefix.size()) &&
                std::memcmp(reinterpret_cast<const void*>(address), prefix.data(), prefix.size()) == 0;
            REX::INFO("[HelmetModel] native sex-aware selector {}", ready ? "verified" : "REJECTED");
            return ready;
        }();
        return supported && addon ? reinterpret_cast<Select>(address)(addon, female ? 1U : 0U) : nullptr;
    }
}
