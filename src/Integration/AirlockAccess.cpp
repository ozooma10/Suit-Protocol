#include "Integration/AirlockAccess.h"
#include "Integration/ReferenceState.h"
#include "Profiling/Profile.h"

#include <cmath>

namespace SuitProtocol::AirlockAccess
{
    namespace
    {
        // Starfield.esm forms named by SuitProtocolAirlock.psc.
        constexpr std::uint32_t kChamberTrigger = 0x00046611; // SQ_Airlock chamber trigger base
        constexpr std::uint32_t kInnerDoorLink = 0x00046615;
        constexpr std::uint32_t kOuterDoorLink = 0x00046616;
        constexpr float kActivationSearchMetres = 12.0F;
        constexpr float kChamberReachMetres = 20.0F;

        float Distance(const RE::TESObjectREFR& a, const RE::TESObjectREFR& b)
        {
            const auto offset = a.data.location - b.data.location;
            return std::sqrt(offset.x * offset.x + offset.y * offset.y + offset.z * offset.z);
        }

        // Game.FindClosestReferenceOfTypeFromRef(trigger, player, 12) for the
        // only case the script uses it: the player's own interior cell.
        std::optional<std::uint32_t> NearestChamberID(RE::PlayerCharacter& player)
        {
            std::uint32_t nearest{};
            float bestSq = kActivationSearchMetres * kActivationSearchMetres;
            if (!player.parentCell) return std::nullopt;
            player.parentCell->ForEachReference([&](const RE::NiPointer<RE::TESObjectREFR>& reference) {
                // Acquiring the base touches its reference count. Only references
                // close enough to replace the current chamber need that lookup.
                const float distSq = reference->data.location.GetSquaredDistance(player.data.location);
                if (!(distSq <= bestSq) || reference->IsDeleted() || reference->IsDisabled()) return RE::BSContainer::ForEachResult::kContinue;
                const auto base = reference->GetBaseObject();
                if (base && base->formID == kChamberTrigger) {
                    bestSq = distSq;
                    nearest = reference->formID;
                }
                return RE::BSContainer::ForEachResult::kContinue;
            });
            return nearest;
        }

        bool Present(const RE::TESObjectREFR* reference)
        {
            return reference && !reference->IsDisabled() && !reference->IsDeleted();
        }
    }

    std::optional<AirlockSnapshot> Read(std::uint32_t cell, std::uint32_t activation, std::uint32_t volume,
        std::span<const std::uint32_t> companions)
    {
        SP_PROFILE_SCOPE("Airlock.Read");
        auto* player = RE::PlayerCharacter::GetSingleton();
        auto* chamber = volume ? RE::TESForm::LookupByID<RE::TESObjectREFR>(volume) : nullptr;
        if (!chamber && activation && player) {
            const auto nearest = NearestChamberID(*player);
            if (!nearest) return std::nullopt;
            if (*nearest) chamber = RE::TESForm::LookupByID<RE::TESObjectREFR>(*nearest);
        }

        AirlockSnapshot snapshot{};
        RE::TESObjectREFR* outer{};
        if (player && player->parentCell && player->parentCell->formID == cell && Present(chamber) &&
            ReferenceState::Is3DLoaded(*chamber) && Distance(*player, *chamber) <= kChamberReachMetres) {
            auto* innerLink = RE::TESForm::LookupByID<RE::BGSKeyword>(kInnerDoorLink);
            auto* outerLink = RE::TESForm::LookupByID<RE::BGSKeyword>(kOuterDoorLink);
            if (!innerLink || !outerLink) return snapshot;
            auto* inner = ReferenceState::GetLinkedRef(*chamber, innerLink);
            outer = ReferenceState::GetLinkedRef(*chamber, outerLink);
            // A direct activation counts only for the authored outer door.
            if (Present(inner) && Present(outer) && (!activation || (outer->formID == activation &&
                !ReferenceState::IsLocked(*outer) && !ReferenceState::IsDoorInaccessible(*outer)))) {
                snapshot.insideState = ReferenceState::GetOpenState(*inner);
                snapshot.outsideState = ReferenceState::GetOpenState(*outer);
                snapshot.inChamber = ReferenceState::IsInTrigger(*chamber, *player);
                for (const auto id : companions) {
                    auto* actor = RE::TESForm::LookupByID<RE::Actor>(id);
                    if (actor && ReferenceState::IsInTrigger(*chamber, *actor)) snapshot.companions.push_back(id);
                }
            }
        }
        if (snapshot.insideState && snapshot.outsideState) {
            snapshot.volume = chamber->formID;
            snapshot.outsideDoor = outer->formID;
        }
        return snapshot;
    }
}
