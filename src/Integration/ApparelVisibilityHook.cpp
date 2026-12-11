#include "Integration/ApparelVisibilityHook.h"

#include "Core/Types.h"
#include "Integration/StarfieldRuntime.h"

#include "REL/FHookStore.h"
#include "REL/THook.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <shared_mutex>
#include <utility>
#include <vector>

namespace SuitProtocol::ApparelVisibilityHook
{
    namespace
    {
        using ComputeMask_t = std::uint32_t(RE::Actor*);
        using ComputeMaskVftHook = REL::THookVFT<ComputeMask_t>;
        using ComputeMaskCallHook = REL::THook<ComputeMask_t>;

        // Verified Starfield 1.16.244 vtables sharing Actor::ComputeApparelVisibilityMask
        // (AddrLib 100538 / RVA 0x18E5650) at primary vtable slot 0x134 (+0x9A0):
        //   0. Actor primary vtable           (AddrLib 451614)
        //   1. PlayerCharacter primary vtable (AddrLib 452447)
        constexpr std::size_t kComputeMaskVftSlot = 0x134;

        struct VftSite
        {
            const char* name;
            REL::ID vtableID;
        };

        constexpr std::array<VftSite, 2> kVftSites{{
            { "[Apparel] Actor::ComputeApparelVisibilityMask (vft)", REL::ID{ 451614 } },
            { "[Apparel] PlayerCharacter::ComputeApparelVisibilityMask (vft)", REL::ID{ 452447 } }
        }};

        // All seven direct CALL5 sites targeting ComputeApparelVisibilityMask in 1.16.244:
        struct CallSite
        {
            const char* name;
            REL::ID callerID;
            std::ptrdiff_t offset;
        };

        constexpr std::array<CallSite, 7> kCallSites{{
            { "[Apparel] ComputeApparelVisibilityMask (call 0)", REL::ID{ 91213 }, 0xC9 },
            { "[Apparel] ComputeApparelVisibilityMask (call 1)", REL::ID{ 91299 }, 0x244 },
            { "[Apparel] ComputeApparelVisibilityMask (call 2)", REL::ID{ 92821 }, 0x3D7 },
            { "[Apparel] ComputeApparelVisibilityMask (call 3)", REL::ID{ 100068 }, 0x1C3 },
            { "[Apparel] ComputeApparelVisibilityMask (call 4)", REL::ID{ 101294 }, 0x2F2 },
            { "[Apparel] ComputeApparelVisibilityMask (PlayerUpdate)", REL::ID{ 103222 }, 0x14F },
            { "[Apparel] ComputeApparelVisibilityMask (call 6)", REL::ID{ 113669 }, 0x601 }
        }};

        std::array<std::optional<ComputeMaskVftHook>, kVftSites.size()>& VftSlots()
        {
            (void)REL::FHookStore::GetSingleton();
            static std::array<std::optional<ComputeMaskVftHook>, kVftSites.size()> hooks;
            return hooks;
        }

        std::array<std::optional<ComputeMaskCallHook>, kCallSites.size()>& CallSlots()
        {
            (void)REL::FHookStore::GetSingleton();
            static std::array<std::optional<ComputeMaskCallHook>, kCallSites.size()> hooks;
            return hooks;
        }

        std::atomic_bool g_installed{ false };
        std::atomic<std::uint8_t> g_playerOverride{ static_cast<std::uint8_t>(HelmetMaskOverride::None) };
        std::atomic<std::uint32_t> g_companionCount{ 0 };
        std::shared_mutex g_companionLock;
        std::vector<std::pair<std::uint32_t, HelmetMaskOverride>> g_companionOverrides;

        thread_local bool g_bypassOverride = false;

        HelmetMaskOverride LookupOverride(std::uint32_t actorFormID) noexcept
        {
            if (actorFormID == kPlayerFormID) {
                return static_cast<HelmetMaskOverride>(g_playerOverride.load(std::memory_order_acquire));
            }
            if (!actorFormID || g_companionCount.load(std::memory_order_acquire) == 0U) {
                return HelmetMaskOverride::None;
            }
            std::shared_lock lock{ g_companionLock };
            for (const auto& [id, mode] : g_companionOverrides) {
                if (id == actorFormID) return mode;
            }
            return HelmetMaskOverride::None;
        }

        std::uint32_t FilterMask(RE::Actor* actor, std::uint32_t vanillaMask) noexcept
        {
            if (!actor || g_bypassOverride || EngineMutationBlocked()) {
                return vanillaMask;
            }
            const auto mode = LookupOverride(actor->formID);
            if (mode == HelmetMaskOverride::None) {
                return vanillaMask;
            }
            return ApplyHelmetMaskOverride(vanillaMask, mode);
        }

        template <std::size_t Index>
        std::uint32_t OnVftComputeMask(RE::Actor* actor)
        {
            const std::uint32_t vanillaMask = (*VftSlots()[Index])(actor);
            return FilterMask(actor, vanillaMask);
        }

        template <std::size_t Index>
        std::uint32_t OnCallComputeMask(RE::Actor* actor)
        {
            const std::uint32_t vanillaMask = (*CallSlots()[Index])(actor);
            return FilterMask(actor, vanillaMask);
        }

        constexpr std::array<ComputeMask_t*, kVftSites.size()> kVftDetours{{
            &OnVftComputeMask<0>,
            &OnVftComputeMask<1>
        }};

        constexpr std::array<ComputeMask_t*, kCallSites.size()> kCallDetours{{
            &OnCallComputeMask<0>,
            &OnCallComputeMask<1>,
            &OnCallComputeMask<2>,
            &OnCallComputeMask<3>,
            &OnCallComputeMask<4>,
            &OnCallComputeMask<5>,
            &OnCallComputeMask<6>
        }};

        void RollbackHooks()
        {
            auto& calls = CallSlots();
            for (auto& slot : calls) {
                if (slot) {
                    if (slot->GetEnabled()) slot->Disable();
                    slot.reset();
                }
            }
            auto& vfts = VftSlots();
            for (auto& slot : vfts) {
                if (slot) {
                    if (slot->GetEnabled()) slot->Disable();
                    slot.reset();
                }
            }
            g_installed.store(false, std::memory_order_release);
        }
    } // namespace

    bool Install()
    {
        if (g_installed.load(std::memory_order_acquire)) return true;

        auto& vfts = VftSlots();
        for (std::size_t i = 0; i < kVftSites.size(); ++i) {
            const auto& site = kVftSites[i];
            vfts[i].emplace(site.name, site.vtableID, kComputeMaskVftSlot, kVftDetours[i]);
            if (!vfts[i]->Enable()) {
                REX::ERROR("[Apparel] could not enable '{}'; rolling back visibility hooks", site.name);
                RollbackHooks();
                return false;
            }
        }

        auto& calls = CallSlots();
        for (std::size_t i = 0; i < kCallSites.size(); ++i) {
            const auto& site = kCallSites[i];
            calls[i].emplace(site.name, site.callerID, site.offset, kCallDetours[i]);
            if (!calls[i]->Init() || !calls[i]->Enable()) {
                REX::ERROR("[Apparel] could not enable '{}'; rolling back visibility hooks", site.name);
                RollbackHooks();
                return false;
            }
        }

        g_installed.store(true, std::memory_order_release);
        REX::INFO("[Feature] apparel visibility mask hooked (2 vtable + 7 call sites)");
        return true;
    }

    bool Installed() noexcept
    {
        return g_installed.load(std::memory_order_acquire);
    }

    std::uint32_t QueryVanillaMask(RE::Actor& actor)
    {
        struct BypassGuard
        {
            bool prev;
            BypassGuard() noexcept : prev(std::exchange(g_bypassOverride, true)) {}
            ~BypassGuard() noexcept { g_bypassOverride = prev; }
        } guard;
        return actor.ComputeApparelVisibilityMask();
    }

    void SetOverride(std::uint32_t actorFormID, HelmetMaskOverride mode)
    {
        if (!actorFormID) return;
        if (actorFormID == kPlayerFormID) {
            g_playerOverride.store(static_cast<std::uint8_t>(mode), std::memory_order_release);
            return;
        }
        std::unique_lock lock{ g_companionLock };
        const auto it = std::ranges::find(g_companionOverrides, actorFormID,
            [](const auto& entry) { return entry.first; });
        if (mode == HelmetMaskOverride::None) {
            if (it != g_companionOverrides.end()) {
                g_companionOverrides.erase(it);
                g_companionCount.store(static_cast<std::uint32_t>(g_companionOverrides.size()),
                    std::memory_order_release);
            }
            return;
        }
        if (it != g_companionOverrides.end()) {
            it->second = mode;
        } else {
            g_companionOverrides.emplace_back(actorFormID, mode);
            g_companionCount.store(static_cast<std::uint32_t>(g_companionOverrides.size()),
                std::memory_order_release);
        }
    }

    void ClearOverride(std::uint32_t actorFormID)
    {
        SetOverride(actorFormID, HelmetMaskOverride::None);
    }

    void ClearAllOverrides()
    {
        g_playerOverride.store(static_cast<std::uint8_t>(HelmetMaskOverride::None), std::memory_order_release);
        std::unique_lock lock{ g_companionLock };
        g_companionOverrides.clear();
        g_companionCount.store(0U, std::memory_order_release);
    }

    HelmetMaskOverride CurrentOverride(std::uint32_t actorFormID) noexcept
    {
        return LookupOverride(actorFormID);
    }

    bool RefreshActorApparel(RE::Actor& actor)
    {
        auto* process = actor.currentProcess;
        auto* middleHigh = process ? process->middleHigh : nullptr;
        if (!middleHigh) return false;
        const auto before = middleHigh->apparelVisibilityMask;

        const auto mask = actor.ComputeApparelVisibilityMask();
        if (mask == before) return true;
        if (!ShouldExpediteApparelRefresh(before, mask)) {
            REX::DEBUG("[Apparel {:08X}] outfit mask {:#x} -> {:#x} left to vanilla", actor.formID, before, mask);
            return true;
        }
        if (actor.currentProcess != process || process->middleHigh != middleHigh) return false;
        middleHigh->apparelVisibilityMask = mask;
        actor.ApplyApparelVisibility();
        REX::DEBUG("[Apparel {:08X}] refreshed native visibility mask {:#x} -> {:#x}", actor.formID, before, mask);
        return true;
    }
}
