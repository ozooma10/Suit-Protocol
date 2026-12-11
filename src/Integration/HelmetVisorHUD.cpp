#include "Integration/HelmetVisorHUD.h"
#include "Profiling/Profile.h"

#include "RE/I/IMenu.h"
#include "RE/S/ScaleformGFxValue.h"
#include "RE/U/UI.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>

namespace SuitProtocol::HelmetVisorHUD
{
    namespace
    {
        constexpr char kCallbackName[] = "OnSuitProtocolHelmetState";

        // Mirrors RE::Scaleform::GFx::Value's verified 0x30-byte layout so we can
        // invoke Starfield 1.16.244's exact ObjectInterface Address Library IDs
        // without relying on commonlibsf-pinned's off-by-1 ObjectInterface table.
        struct RawGFxValue
        {
            void* prev;
            void* next;
            void* objectInterface;
            std::int32_t type;
            std::uint32_t pad1C;
            void* valueData;
            std::size_t dataAux;
        };
        static_assert(sizeof(RawGFxValue) == sizeof(RE::Scaleform::GFx::Value));
        static_assert(offsetof(RawGFxValue, objectInterface) == 0x10);
        static_assert(offsetof(RawGFxValue, type) == 0x18);
        static_assert(offsetof(RawGFxValue, valueData) == 0x20);

        // Verified 1.16.244 against Starfield.exe callers:
        // - 0x14038CB2F calls 0x143352560 (ID 169748): ObjectInterface::HasMember(iface, data, name, isDisplayObj)
        // - 0x14138FB61 calls 0x1433530B0 (ID 169751): ObjectInterface::Invoke(iface, data, result, name, args, count, isDisplayObj)
        bool GFxHasMember(void* objectInterface, void* data, const char* name, bool isDisplayObject) noexcept
        {
            using Fn = bool (*)(void*, void*, const char*, bool);
            static const REL::Relocation<Fn> fn{ REL::ID(169748) };
            return fn(objectInterface, data, name, isDisplayObject);
        }

        bool GFxInvoke(void* objectInterface, void* data, RE::Scaleform::GFx::Value* result, const char* name,
            const RE::Scaleform::GFx::Value* args, std::size_t numArgs, bool isDisplayObject) noexcept
        {
            using Fn = bool (*)(void*, void*, RE::Scaleform::GFx::Value*, const char*,
                const RE::Scaleform::GFx::Value*, std::size_t, bool);
            static const REL::Relocation<Fn> fn{ REL::ID(169751) };
            return fn(objectInterface, data, result, name, args, numArgs, isDisplayObject);
        }

        struct MenuSlot
        {
            const char* name{};
            const RE::IMenu* lastMenu{};
            std::uint32_t seenGeneration{};
            bool lastEquipped{};
            bool lastSealed{};
            bool hasDelivered{};
            bool probed{};
            bool supported{};
        };

        std::array<MenuSlot, 2> g_slots{{
            { .name = "HUDMenu" },
            { .name = "MonocleMenu" }
        }};
        std::array<std::atomic<std::uint32_t>, 2> g_menuGeneration{};
        std::array<std::atomic_bool, 2> g_menuOpenHint{};
        std::atomic_bool g_menuHintsSeeded{};

        const RE::BSFixedString& MenuNameFor(std::size_t index)
        {
            static const std::array<RE::BSFixedString, 2> kNames{
                RE::BSFixedString{ "HUDMenu" },
                RE::BSFixedString{ "MonocleMenu" }
            };
            return kNames[index];
        }

        void ResetSlot(MenuSlot& slot, std::uint32_t generation) noexcept
        {
            slot.lastMenu = nullptr;
            slot.seenGeneration = generation;
            slot.hasDelivered = false;
            slot.probed = false;
            slot.supported = false;
        }
    } // namespace

    void NotifyMenuOpenClose(bool isHUDMenu, bool opening) noexcept
    {
        const std::size_t index = isHUDMenu ? 0u : 1u;
        g_menuOpenHint[index].store(opening, std::memory_order_release);
        g_menuGeneration[index].fetch_add(1u, std::memory_order_acq_rel);
    }

    void SeedMenuOpenState(bool hudOpen, bool monocleOpen) noexcept
    {
        g_menuOpenHint[0].store(hudOpen, std::memory_order_release);
        g_menuOpenHint[1].store(monocleOpen, std::memory_order_release);
        g_menuHintsSeeded.store(true, std::memory_order_release);
        g_menuGeneration[0].fetch_add(1u, std::memory_order_acq_rel);
        g_menuGeneration[1].fetch_add(1u, std::memory_order_acq_rel);
    }

    void ResetCachedState() noexcept
    {
        for (std::size_t i = 0; i < g_slots.size(); ++i) {
            ResetSlot(g_slots[i], g_menuGeneration[i].load(std::memory_order_acquire));
        }
    }

    void SyncPlayerHelmetState(bool equipped, bool sealed, bool force) noexcept
    {
        auto* ui = RE::UI::GetSingleton();
        if (!ui) return;

        for (std::size_t i = 0; i < g_slots.size(); ++i) {
            auto& slot = g_slots[i];
            const std::uint32_t gen = g_menuGeneration[i].load(std::memory_order_acquire);

            if (!force && slot.seenGeneration == gen) {
                if (slot.hasDelivered && slot.lastEquipped == equipped && slot.lastSealed == sealed) {
                    continue;
                }
                if (slot.probed && !slot.supported) {
                    continue;
                }
                if (g_menuHintsSeeded.load(std::memory_order_acquire) &&
                    !g_menuOpenHint[i].load(std::memory_order_acquire) &&
                    !slot.lastMenu && !slot.probed && !slot.hasDelivered) {
                    continue;
                }
            }

            const auto& menuName = MenuNameFor(i);
            if (!ui->IsMenuOpen(menuName)) {
                if (slot.lastMenu || slot.probed || slot.hasDelivered || slot.seenGeneration != gen) {
                    ResetSlot(slot, gen);
                }
                continue;
            }

            const auto* entry = ui->GetMenuEntry(menuName);
            auto* menu = entry ? entry->menu.get() : nullptr;
            if (!menu || !menu->uiMovie.get() || !menu->menuObj.IsObject()) {
                // Menu is still loading its Scaleform movie; retry on the next tick.
                continue;
            }

            const auto& raw = reinterpret_cast<const RawGFxValue&>(menu->menuObj);
            if (!raw.objectInterface || !raw.valueData) {
                continue;
            }
            const bool isDisplayObject = menu->menuObj.IsDisplayObject();

            SP_PROFILE_SCOPE("UI.VisorHUDSync");

            if (!slot.probed || slot.lastMenu != menu || slot.seenGeneration != gen) {
                const bool hasCallback = GFxHasMember(raw.objectInterface, raw.valueData, kCallbackName, isDisplayObject);
                slot.lastMenu = menu;
                slot.seenGeneration = gen;
                slot.probed = true;
                slot.supported = hasCallback;
                slot.hasDelivered = false;
                if (hasCallback) {
                    REX::INFO("[VisorHUD] connected to '{}' callback '{}'", slot.name, kCallbackName);
                } else {
                    REX::DEBUG("[VisorHUD] '{}' does not expose '{}'", slot.name, kCallbackName);
                }
            }

            if (!slot.supported) {
                continue;
            }
            if (!force && slot.hasDelivered && slot.lastEquipped == equipped && slot.lastSealed == sealed) {
                continue;
            }

            // Unmanaged boolean GFx::Values: construction/destruction never invokes ObjectAddRef/ObjectRelease.
            const std::array<RE::Scaleform::GFx::Value, 2> args{
                RE::Scaleform::GFx::Value{ equipped },
                RE::Scaleform::GFx::Value{ sealed }
            };
            const bool invoked = GFxInvoke(raw.objectInterface, raw.valueData, nullptr, kCallbackName,
                args.data(), args.size(), isDisplayObject);
            if (invoked) {
                const bool changed = !slot.hasDelivered || slot.lastEquipped != equipped || slot.lastSealed != sealed;
                slot.lastEquipped = equipped;
                slot.lastSealed = sealed;
                slot.hasDelivered = true;
                if (changed) {
                    REX::DEBUG("[VisorHUD] '{}' <- equipped={} sealed={}", slot.name, equipped, sealed);
                }
            } else {
                REX::DEBUG("[VisorHUD] '{}' invoke '{}' returned false", slot.name, kCallbackName);
            }
        }
    }
} // namespace SuitProtocol::HelmetVisorHUD
