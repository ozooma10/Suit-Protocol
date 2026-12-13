#include "Integration/FavoriteHelmetHook.h"

#include "Core/FavoriteHelmetPolicy.h"
#include "Integration/StarfieldRuntime.h"
#include "Integration/StarfieldRuntimeDetail.h"
#include "RuntimeService.h"

#include "RE/A/ActorEquipManager.h"
#include "RE/B/BGSObjectInstance.h"
#include "REL/FHookStore.h"
#include "REL/THook.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <intrin.h>
#include <optional>

namespace SuitProtocol::FavoriteHelmetHook
{
    namespace
    {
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
                    return service.QueueFavoriteToggle(input.formID) || original(favoritesManager, slot);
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

        using Unequip = bool (*)(RE::ActorEquipManager*, RE::Actor*, const RE::BGSObjectInstance&,
            const RE::BGSEquipSlot*, bool, bool, bool, bool, const RE::BGSEquipSlot*);
        Unequip g_unequip{};
        REX::W32::HMODULE g_grid{};

        bool OnUnequip(RE::ActorEquipManager* manager, RE::Actor* actor, const RE::BGSObjectInstance& item,
            const RE::BGSEquipSlot* slot, bool queued, bool forced, bool sounds, bool now, const RE::BGSEquipSlot* replacing)
        {
            // The game owns this entry. Grid's synchronous selection is the
            // only caller we handle, even if another mod runs with the wheel open.
            if (actor && actor == RE::PlayerCharacter::GetSingleton() && item.object && !EngineMutationBlocked()) {
                auto& service = RuntimeService::Get();
                const auto state = service.FavoriteHelmetState();
                const auto form = item.object->formID;
                if (HandlesEquippedFavorite(state, form)) {
                    REX::W32::MEMORY_BASIC_INFORMATION info{};
                    const bool fromGrid = REX::W32::VirtualQuery(_ReturnAddress(), &info, sizeof(info)) &&
                        info.allocationBase == g_grid;
                    const auto* armor = item.object->As<RE::TESObjectARMO>();
                    try {
                        if (RouteGridUnequip({
                                .gridCaller = fromGrid, .player = true,
                                .standaloneHelmet = fromGrid && armor && RuntimeDetail::IsStandaloneHelmetArmor(*armor),
                                .explicitSlot = slot != nullptr, .queued = queued, .forced = forced,
                                .playSounds = sounds, .applyNow = now, .replacing = replacing != nullptr },
                                state, form, [&](auto id) { return service.QueueFavoriteToggle(id); })) {
                            return true;
                        }
                    } catch (...) {
                        REX::WARN("[Favorites] Grid toggle unavailable, keeping the original unequip");
                    }
                }
            }
            return g_unequip(manager, actor, item, slot, queued, forced, sounds, now, replacing);
        }

        void InstallGrid()
        {
            g_grid = REX::W32::GetModuleHandleW(L"FavoritesMenuGrid.dll");
            if (!g_grid) return;
            // 1.16.244 ActorEquipManager::UnequipObject starts with a single
            // five-byte, position-independent mov [rsp+18h], rbx. Leave an
            // unfamiliar or previously detoured entry untouched.
            constexpr std::array<std::uint8_t, 5> first{ 0x48, 0x89, 0x5C, 0x24, 0x18 };
            constexpr auto size = first.size() + sizeof(REL::ASM::JMP14);
            REL::Relocation<std::uintptr_t> target{ RE::ID::ActorEquipManager::UnequipObject };
            const auto address = target.address();
            auto& trampoline = REL::GetTrampoline();
            if (!address || std::memcmp(reinterpret_cast<const void*>(address), first.data(), first.size()) != 0 ||
                trampoline.free_size() < size + sizeof(REL::ASM::JMP14)) {
                REX::WARN("[Favorites] Grid detected but unequip hook unavailable, leaving Grid unchanged");
                return;
            }
            auto* gateway = static_cast<std::byte*>(trampoline.allocate(size));
            std::memcpy(gateway, first.data(), first.size());
            const REL::ASM::JMP14 resume{ address + first.size() };
            std::memcpy(gateway + first.size(), &resume, sizeof(resume));
            g_unequip = reinterpret_cast<Unequip>(gateway);
            target.write_jmp<5>(&OnUnequip);
            REX::INFO("[Favorites] Favorites Menu Grid detected, equipped helmet routing active");
        }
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

        InstallGrid();
        REX::INFO("[Feature] favorite helmet toggle hooked");
        return true;
    }
}
