#include "Integration/HelmetVisorHUD.h"
#include "Core/VisorHUDState.h"
#include "Profiling/Profile.h"
#include "Util/Clock.h"

#include "RE/I/IMenu.h"
#include "RE/S/ScaleformGFxValue.h"
#include "RE/U/UI.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>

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
            VisorHUDMenuState state{};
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
            g_slots[i].state.Reset(g_menuGeneration[i].load(std::memory_order_acquire));
        }
    }

    void SyncPlayerHelmetState(bool equipped, bool sealed, bool force) noexcept
    {
        auto* ui = RE::UI::GetSingleton();
        if (!ui) return;

        const double now = Util::NowSeconds();
        const bool hintsSeeded = g_menuHintsSeeded.load(std::memory_order_acquire);

        for (std::size_t i = 0; i < g_slots.size(); ++i) {
            auto& slot = g_slots[i];
            auto& state = slot.state;
            const std::uint32_t gen = g_menuGeneration[i].load(std::memory_order_acquire);
            const bool openHint = hintsSeeded && g_menuOpenHint[i].load(std::memory_order_acquire);

            if (state.ShouldSkipPoll(now, gen, equipped, sealed, force, hintsSeeded, openHint)) {
                continue;
            }

            const auto& menuName = MenuNameFor(i);
            if (!ui->IsMenuOpen(menuName)) {
                if (state.lastMenuAddr || state.probed || state.hasDelivered || state.seenGeneration != gen) {
                    state.Reset(gen);
                }
                continue;
            }

            const auto* entry = ui->GetMenuEntry(menuName);
            auto* menu = entry ? entry->menu.get() : nullptr;
            if (!menu || !menu->uiMovie.get() || !menu->menuObj.IsObject()) {
                // Menu is still loading its Scaleform movie; retry on the next tick.
                continue;
            }

            RawGFxValue raw{};
            std::memcpy(&raw, &menu->menuObj, sizeof(raw));
            if (!raw.objectInterface || !raw.valueData) {
                continue;
            }
            const bool isDisplayObject = menu->menuObj.IsDisplayObject();
            const auto menuAddr = reinterpret_cast<std::uintptr_t>(menu);

            SP_PROFILE_SCOPE("UI.VisorHUDSync");

            if (state.NeedsProbe(menuAddr, gen, now, force)) {
                const bool wasExhausted = state.ProbeExhausted();
                const bool hasCallback = GFxHasMember(raw.objectInterface, raw.valueData, kCallbackName, isDisplayObject);
                state.RecordProbe(menuAddr, gen, hasCallback, now);
                if (hasCallback) {
                    REX::INFO("[VisorHUD] connected to '{}' callback '{}'", slot.name, kCallbackName);
                } else if (!wasExhausted && state.ProbeExhausted()) {
                    REX::DEBUG("[VisorHUD] '{}' does not expose '{}'", slot.name, kCallbackName);
                }
            }

            if (!state.ShouldInvoke(equipped, sealed, now, force)) {
                continue;
            }

            // Unmanaged boolean GFx::Values: construction/destruction never invokes ObjectAddRef/ObjectRelease.
            const std::array<RE::Scaleform::GFx::Value, 2> args{
                RE::Scaleform::GFx::Value{ equipped },
                RE::Scaleform::GFx::Value{ sealed }
            };
            const bool changed = !state.hasDelivered || state.lastEquipped != equipped || state.lastSealed != sealed;
            const std::uint8_t prevFailures = state.invokeFailures;
            const bool invoked = GFxInvoke(raw.objectInterface, raw.valueData, nullptr, kCallbackName,
                args.data(), args.size(), isDisplayObject);
            state.RecordInvoke(invoked, equipped, sealed, now);
            if (invoked) {
                if (changed) {
                    REX::DEBUG("[VisorHUD] '{}' <- equipped={} sealed={}", slot.name, equipped, sealed);
                }
            } else if (prevFailures == 0U) {
                REX::DEBUG("[VisorHUD] '{}' invoke '{}' returned false; retrying", slot.name, kCallbackName);
            } else if (state.InvokeExhausted() && prevFailures < VisorHUDMenuState::kMaxInvokeFailures) {
                REX::WARN("[VisorHUD] '{}' invoke '{}' failed {} times; pausing delivery until menu reload or resync",
                    slot.name, kCallbackName, VisorHUDMenuState::kMaxInvokeFailures);
            }
        }
    }
} // namespace SuitProtocol::HelmetVisorHUD
