#include "Integration/HelmetAppearance.h"
#include "Integration/HelmetModelSelection.h"
#include "Util/FrameProfiler.h"

namespace SuitProtocol
{
    void ApplyHelmetAppearance(const RE::NiPointer<RE::NiAVObject>& clone, RE::TESObjectARMO& armor,
        RE::TBO_InstanceData* instance, const RE::Actor& wearer, std::uint32_t wornAddonID)
    {
        FrameProfiler::Scope scope{ PerfZone::MaterialSwap };
        // A loose worn clone needs the selected ARMA's model swaps. The
        // equipped instance and its AVM keywords still belong to the ARMO.
        const RE::TESModel* model = &armor.worldModels[0];
        if (const auto* npc = wornAddonID ? wearer.GetNPC() : nullptr) {
            for (const auto& entry : armor.modelArray) {
                if (!entry.armorAddon || entry.armorAddon->formID != wornAddonID) continue;
                if (const auto* selected = ResolveHelmetWornModel(entry.armorAddon, npc->IsFemale())) model = selected;
                break;
            }
        }
        using ApplySwaps = void (*)(RE::NiAVObject*, const RE::TESModel*, std::uintptr_t, RE::TBO_InstanceData*);
        static const REL::Relocation<ApplySwaps> applySwaps{ REL::ID(41678) };
        applySwaps(clone.get(), model, 0, instance);

        // Workbench skins can also supply AVM keywords. Replay only the AVM
        // branch after swaps, using the wearer for sex-specific variants.
        // Steam 1.16.244, OSF RE rendering.helmet_clone_materials.
        std::uint32_t skinKeywords = 0;
        if (auto* keywords = instance ? instance->GetKeywordData() : nullptr) {
            using MatchesAVM = bool (*)(const RE::BGSKeyword*, const RE::TESObjectREFR*);
            using ApplyAVM = void (*)(const RE::NiPointer<RE::NiAVObject>&, const RE::BGSKeyword*);
            static const REL::Relocation<MatchesAVM> matchesAVM{ REL::ID(37552) };
            static const REL::Relocation<ApplyAVM> applyAVM{ REL::ID(37331) };
            keywords->ForEachKeyword([&](const RE::BGSKeyword* keyword) {
                if (matchesAVM(keyword, &wearer)) {
                    applyAVM(clone, keyword);
                    ++skinKeywords;
                }
                return RE::BSContainer::ForEachResult::kContinue;
            });
        }
        REX::INFO("[HelmetAppearance] applied helmet {:08X} material swaps to '{}' (AVM keywords={})",
            armor.formID, clone->name.c_str(), skinKeywords);
    }
}
