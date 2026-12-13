#include "Integration/HelmetVisorHUD.h"
#include "Integration/AstroNAV.h"
#include "Core/VisorHUDState.h"
#include "Profiling/Profile.h"
#include "Util/Clock.h"

#include "RE/I/IMenu.h"
#include "RE/S/ScaleformGFxValue.h"
#include "RE/U/UI.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>

namespace SuitProtocol::HelmetVisorHUD
{
    namespace
    {
        constexpr char kCallbackName[] = "OnSuitProtocolHelmetState";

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
        AstroNAV::Reset();
        for (std::size_t i = 0; i < g_slots.size(); ++i) {
            g_slots[i].state.Reset(g_menuGeneration[i].load(std::memory_order_acquire));
        }
    }

    void SyncPlayerHelmetState(bool equipped, bool sealed, bool force) noexcept
    {
        AstroNAV::Publish(equipped, sealed, force);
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

            // IsMenuOpen also accepts a pending show. LoadMovie publishes the
            // movie and root before the worker finishes binding HUD data.
            // Even a forced resync must wait for this instance to be active.
            const auto menu = ui->GetMenu(menuName);
            if (!menu || !std::ranges::contains(ui->menuArray, menu) ||
                (menu->flags & RE::IMenu::kAdvancesMovie) == 0U ||
                g_menuGeneration[i].load(std::memory_order_acquire) != gen) {
                continue;
            }
            if (!menu->uiMovie || !menu->uiMovie->asMovieRoot || !menu->menuObj.IsObject()) {
                continue;
            }

            const auto menuAddr = reinterpret_cast<std::uintptr_t>(menu.get());

            SP_PROFILE_SCOPE("UI.VisorHUDSync");

            if (state.NeedsProbe(menuAddr, gen, now, force)) {
                const bool wasExhausted = state.ProbeExhausted();
                const bool hasCallback = menu->menuObj.HasMember(kCallbackName);
                state.RecordProbe(menuAddr, gen, hasCallback, now);
                if (hasCallback) {
                    REX::INFO("[VisorHUD] connected to '{}' callback '{}'", slot.name, kCallbackName);
                } else if (!wasExhausted && state.ProbeExhausted()) {
                    REX::DEBUG("[VisorHUD] '{}' does not expose '{}'", slot.name, kCallbackName);
                }
            }

            if (!state.ShouldInvoke(equipped, sealed, now, force) ||
                g_menuGeneration[i].load(std::memory_order_acquire) != gen) {
                continue;
            }

            // Unmanaged boolean GFx::Values: construction/destruction never invokes ObjectAddRef/ObjectRelease.
            const std::array<RE::Scaleform::GFx::Value, 2> args{
                RE::Scaleform::GFx::Value{ equipped },
                RE::Scaleform::GFx::Value{ sealed }
            };
            const bool changed = !state.hasDelivered || state.lastEquipped != equipped || state.lastSealed != sealed;
            const std::uint8_t prevFailures = state.invokeFailures;
            const bool invoked = menu->menuObj.Invoke(kCallbackName, nullptr, args.data(), args.size());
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
