#include "Integration/HelmetAppearance.h"

#include "Util/ModuleImage.h"
#include "Util/SceneGraphRead.h"

namespace SuitProtocol
{
    bool ApplyHelmetAppearance(RE::NiAVObject* clone, RE::TESObjectARMO* armor, RE::TBO_InstanceData* instance)
    {
        namespace Read = OSF::RE::GraphRead;
        // 1.16.244: Clone3D's finalizer (A6F38C) calls this only when given a
        // requester. A null requester is required for our ground-model clones,
        // so replay this omitted step explicitly. R8 is unused. The helper
        // enumerates TESModel swaps, then instance vslot 0x78's swap array.
        // See docs/HELMET_APPEARANCE.md for static and runtime evidence.
        using Apply = void (*)(RE::NiAVObject*, RE::TESModel*, std::uintptr_t, RE::TBO_InstanceData*);
        static const auto address = REL::Relocation<std::uintptr_t>{ REL::ID(41678) }.address();
        static const bool supported = [] {
            const auto base = Util::GetStarfieldBase();
            constexpr std::array<std::uint8_t, 16> prefix{ 0x48,0x85,0xC9,0x0F,0x84,0xE3,0,0,0,0x4C,0x8B,0xDC,0x49,0x89,0x5B,0x10 };
            constexpr std::array<std::uint8_t, 5> getter{ 0x48,0x8D,0x41,0x68,0xC3 };
            const bool ready = base && address == base + 0x4452C0 &&
                Util::IsReadableRange(address, prefix.size()) && Util::IsReadableRange(base + 0x3B0F10, getter.size()) &&
                std::memcmp(reinterpret_cast<const void*>(address), prefix.data(), prefix.size()) == 0 &&
                std::memcmp(reinterpret_cast<const void*>(base + 0x3B0F10), getter.data(), getter.size()) == 0;
            REX::INFO("[HelmetAppearance] native material contract {}", ready ? "verified" : "REJECTED");
            return ready;
        }();
        if (!supported || !clone || !armor) return false;

        std::uint32_t swaps{};
        if (instance) {
            const auto p = reinterpret_cast<std::uintptr_t>(instance);
            const auto base = Util::GetStarfieldBase();
            std::uintptr_t vtable{}, getter{}, data{};
            if (!Read::Pointer(p, vtable) || vtable != base + 0x4B85648 ||
                !Read::Pointer(vtable + 0x78, getter) || getter != base + 0x3B0F10 ||
                !Read::U32(p + 0x68, swaps) || swaps > 256 ||
                !Read::Pointer(p + 0x70, data) || (swaps && !data)) {
                REX::WARN("[HelmetAppearance] helmet {:08X} instance contract rejected", armor->formID);
                return false;
            }
        }
        auto* model = &armor->worldModels[0];
        std::uint32_t modelFlags{};
        if (!Read::U32(reinterpret_cast<std::uintptr_t>(model) + 0x1C, modelFlags)) return false;
        reinterpret_cast<Apply>(address)(clone, model, 0, instance);
        REX::INFO("[HelmetAppearance] applied helmet {:08X} modelSwaps={} + {} instance swap(s) to '{}'",
            armor->formID, (modelFlags & 0x200) != 0, swaps, clone->name.c_str());
        return true;
    }
}
