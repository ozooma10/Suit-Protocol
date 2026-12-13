#include "Integration/FavoriteHelmetHook.h"

#include "Core/FavoriteHelmetPolicy.h"
#include "Integration/StarfieldRuntime.h"
#include "Integration/StarfieldRuntimeDetail.h"
#include "RuntimeService.h"

#include "REL/FHookStore.h"
#include "REL/THook.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace SuitProtocol::FavoriteHelmetHook
{
    namespace
    {
        std::atomic_bool g_installed{};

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
                    input.isStandaloneHelmet = RuntimeDetail::IsStandaloneHelmetArmor(*armor);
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

    // Called while a replacement menu holds its own inventory lock. Never
    // rescan inventory or queue a second activation from this query.
    extern "C" __declspec(dllexport) bool SuitProtocol_HandlesFavoriteHelmetV1(std::uint32_t formID) noexcept
    {
        return g_installed.load(std::memory_order_acquire) && !EngineMutationBlocked() &&
            HandlesEquippedFavorite(RuntimeService::Get().FavoriteHelmetState(), formID);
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

        g_installed.store(true, std::memory_order_release);
        REX::INFO("[Feature] favorite helmet toggle hooked");
        return true;
    }
}
