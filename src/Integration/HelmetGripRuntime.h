#pragma once
#include "Core/BeltTether.h"
#include "Core/CarriedAlignment.h"
#include <span>
#include <string>
namespace RE
{
    class Actor;
    class TESObjectARMO;
} // namespace RE
namespace SuitProtocol::Grip
{
    bool Install();
    bool Select(RE::Actor* actor,
                RE::TESObjectARMO* armor,
                bool removal,
                const HelmetModelFit* fit = nullptr,
                const std::array<float, 3>& tetherReachDeltaActor = {},
                bool leftHand = false);
    // Game-thread only. Returns a value so reloads cannot invalidate runtime caches.
    std::optional<CarriedAlignment> CarriedFit(RE::Actor* actor, RE::TESObjectARMO* armor);
    // Solve a rigid ground-to-worn model correction directly from live VFS NIF/.mesh
    // assets when no shipped, installed, or Studio alignment matches.
    std::optional<HelmetModelFit> RuntimeHelmetFit(std::string_view ground, std::span<const std::string> wornPaths, bool& pending);
    bool HasPendingRuntimeFit() noexcept;
    void CollectRuntimeFit();
    std::uint64_t CompletedFits();
    // Translation-only centering fallback for unfitted ground NIFs whose centroid
    // is offset from Constellation's reference shell.
    std::optional<HelmetModelFit> AutoCenterFit(std::string_view ground);
    // Rear-right outward shift in C_Hips local coordinates (metres) for helmets
    // wider or deeper than Constellation so they clear the resting glove and thigh.
    std::optional<std::array<float, 3>> HipClearanceOffset(RE::TESObjectARMO* armor, const HelmetModelFit* fit);
    // Cached measured helmet profile (including chin-collar hook point) for belt-tether placement.
    const HelmetProfile* CachedProfileForHelmet(RE::TESObjectARMO* armor, const HelmetModelFit* fit);
    RE::TESObjectARMO* EquippedSuit(RE::Actor* actor);
    // Measure/lookup the equipped spacesuit's rear-right belt & hip radii (adjusted for actor body morphs).
    // On a cold cache miss, schedules staged VFS preload + off-thread measurement and returns the
    // baseline profile with *outPending = true until CompletedSuitMeasures() advances.
    SuitHipProfile ResolveSuitHipProfile(RE::Actor* actor, const RE::TESObjectARMO* suitArmor, bool* outPending);
    std::uint64_t CompletedSuitMeasures();
    // Returns true when the ground NIF carries a skin reference or points at
    // skinned external .mesh resources (weightsPerVertex > 0).
    enum class GroundCheck { Fit, Thumbnail };
    bool HasSkinnedGroundModel(std::string_view ground, GroundCheck check = GroundCheck::Fit);
    std::uint64_t FitRevision(RE::Actor* actor);
    void Clear(unsigned actor);
    void ResetWorld();
} // namespace SuitProtocol::Grip
