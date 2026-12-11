#include "Integration/FavoriteHelmetHook.h"

#include "Core/FavoriteHelmetPolicy.h"
#include "Integration/StarfieldRuntime.h"
#include "Integration/StarfieldRuntimeDetail.h"
#include "RuntimeService.h"

#include "REL/FHookStore.h"
#include "REL/THook.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace SuitProtocol::FavoriteHelmetHook
{
    namespace
    {
        constexpr RE::TESFormID kArmorTypeSpacesuitHelmetFormID = 0x0023C7C1;
        constexpr RE::TESFormID kArmorTypeSpacesuitBodyFormID = 0x0023C7C0;
        constexpr std::uint32_t kHelmetSlotMask = 1U << (36U - 30U); // Biped slot 36.

        // All three Favorites activation paths funnel into FavoritesManager::UseQuickkey (113918):
        //   0. FavoritesManager::OnButtonEvent (113916 + 0x5F) — keyboard quickkeys 1-0, [, ]
        //   1. FavoritesMenu selection          (113938 + 0xBA) — direct cross selection
        //   2. FavoritesMenu UI task thunk      (114003 + 0x0B) — deferred cross selection
        struct HookSite
        {
            const char* name;
            REL::ID callerID;
            std::ptrdiff_t offset;
        };

        constexpr std::array<HookSite, 3> kHookSites{{
            { "[Favorites] UseQuickkey (OnButtonEvent)", REL::ID{ 113916 }, 0x5F },
            { "[Favorites] UseQuickkey (FavoritesMenu)", REL::ID{ 113938 }, 0xBA },
            { "[Favorites] UseQuickkey (FavoritesMenuTask)", REL::ID{ 114003 }, 0x0B }
        }};

        using UseQuickkeyHook = REL::THook<bool(void*, std::uint8_t)>;

        std::array<std::optional<UseQuickkeyHook>, kHookSites.size()>& HookSlots()
        {
            (void)REL::FHookStore::GetSingleton();
            static std::array<std::optional<UseQuickkeyHook>, kHookSites.size()> hooks;
            return hooks;
        }

        bool IsStandaloneHelmetArmor(const RE::TESObjectARMO& armor)
        {
            auto* spacesuitBodyKeyword = RE::TESForm::LookupByID<RE::BGSKeyword>(kArmorTypeSpacesuitBodyFormID);
            if (spacesuitBodyKeyword && armor.HasKeyword(spacesuitBodyKeyword)) return false;

            const auto slots = armor.bipedModelData.bipedObjectSlots | RuntimeDetail::AddonSlots(armor);
            if ((slots & kHelmetSlotMask) != 0U) return true;

            auto* spacesuitHelmetKeyword = RE::TESForm::LookupByID<RE::BGSKeyword>(kArmorTypeSpacesuitHelmetFormID);
            if (spacesuitHelmetKeyword && armor.HasKeyword(spacesuitHelmetKeyword)) return true;

            auto* helmetKeyword = RuntimeDetail::LookupEditorID<RE::BGSKeyword>("ArmorTypeHelmet");
            return helmetKeyword && armor.HasKeyword(helmetKeyword);
        }

        FavoriteQuickkeyInput InspectFavoriteSlot(std::uint8_t slot, const FavoriteHelmetSnapshot& state)
        {
            FavoriteQuickkeyInput input{ .state = state };
            if (!state.ready || slot > kMaxFavoriteQuickkeySlot || EngineMutationBlocked()) return input;
            auto* player = RE::PlayerCharacter::GetSingleton();
            if (!player) return input;

            const auto targetSlot = static_cast<std::int8_t>(slot);
            player->ForEachInventoryItem([&](const RE::BGSInventoryItem& item) {
                if (item.unk24 != targetSlot) return RE::BSContainer::ForEachResult::kContinue;
                input.itemFound = true;
                input.itemEquipped = item.IsEquipped();
                if (const auto* armor = item.object ? item.object->As<RE::TESObjectARMO>() : nullptr) {
                    input.formID = armor->formID;
                    input.isStandaloneHelmet = IsStandaloneHelmetArmor(*armor);
                }
                return RE::BSContainer::ForEachResult::kStop;
            });
            return input;
        }

        template <std::size_t Index>
        bool OnUseQuickkey(void* favoritesManager, std::uint8_t slot)
        {
            const auto& original = *HookSlots()[Index];
            auto& service = RuntimeService::Get();
            try {
                const auto state = service.FavoriteHelmetState();
                const auto input = InspectFavoriteSlot(slot, state);
                switch (DecideFavoriteQuickkey(input)) {
                case FavoriteQuickkeyAction::PassThrough:
                    return original(favoritesManager, slot);
                case FavoriteQuickkeyAction::ToggleEquipped:
                    REX::DEBUG("[Favorites] slot {} toggling equipped helmet {:08X}", slot, input.formID);
                    service.QueueFavoriteToggle();
                    return true;
                case FavoriteQuickkeyAction::EquipUnequipped: {
                    const auto token = service.BeginFavoriteEquip(input.formID);
                    const bool equipped = original(favoritesManager, slot);
                    if (!equipped) {
                        service.CancelFavoriteEquip(token);
                    } else {
                        REX::DEBUG("[Favorites] slot {} armed stow-to-head equip for helmet {:08X}", slot, input.formID);
                    }
                    return equipped;
                }
                }
            } catch (const std::exception& e) {
                REX::ERROR("[Favorites] quickkey hook failed for slot {}: {}", slot, e.what());
            } catch (...) {
                REX::ERROR("[Favorites] quickkey hook failed for slot {}", slot);
            }
            return original(favoritesManager, slot);
        }

        constexpr std::array<bool (*)(void*, std::uint8_t), kHookSites.size()> kDetours{{
            &OnUseQuickkey<0>,
            &OnUseQuickkey<1>,
            &OnUseQuickkey<2>
        }};
    }

    bool Install()
    {
        auto& slots = HookSlots();
        if (slots[0] && slots[0]->GetEnabled()) return true;

        for (std::size_t i = 0; i < kHookSites.size(); ++i) {
            const auto& site = kHookSites[i];
            slots[i].emplace(site.name, site.callerID, site.offset, kDetours[i]);
            if (!slots[i]->Init() || !slots[i]->Enable()) {
                REX::ERROR("[Favorites] could not enable '{}'; rolling back favorite helmet hooks", site.name);
                for (std::size_t j = 0; j <= i; ++j) {
                    if (slots[j]) {
                        if (slots[j]->GetEnabled()) slots[j]->Disable();
                        slots[j].reset();
                    }
                }
                return false;
            }
        }

        REX::INFO("[Feature] favorite helmet toggle hooked");
        return true;
    }
}
