#include "Integration/AirlockAccess.h"
#include "Integration/ReferenceState.h"
#include "Util/CellReferences.h"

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
            float best = kActivationSearchMetres;
            const bool scanned = Util::ForEachLoadedCellReference(player.parentCell, [&](const RE::NiPointer<RE::TESObjectREFR>& reference) {
                // Acquiring the base touches its reference count. Only references
                // close enough to replace the current chamber need that lookup.
                const float metres = Distance(*reference, player);
                if (!(metres <= best)) return RE::BSContainer::ForEachResult::kContinue;
                const auto base = reference->GetBaseObject();
                if (base && base->formID == kChamberTrigger && !reference->IsDeleted()) {
                    best = metres;
                    nearest = reference->formID;
                }
                return RE::BSContainer::ForEachResult::kContinue;
            });
            if (!scanned) return std::nullopt;
            return nearest;
        }

        bool Present(const RE::TESObjectREFR* reference)
        {
            return reference && !reference->IsDisabled() && !reference->IsDeleted();
        }
    }

    std::optional<AirlockSnapshot> Read(std::uint32_t cell, std::uint32_t activation, std::uint32_t volume,
        const std::vector<std::uint32_t>& companions)
    {
        if (!ReferenceState::Verified()) {
            static bool logged{};
            if (!std::exchange(logged, true)) REX::WARN("[AirlockAccess] native airlock check unavailable; Papyrus remains in use");
            return std::nullopt;
        }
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
            auto* inner = ReferenceState::GetLinkedRef(*chamber, RE::TESForm::LookupByID<RE::BGSKeyword>(kInnerDoorLink));
            outer = ReferenceState::GetLinkedRef(*chamber, RE::TESForm::LookupByID<RE::BGSKeyword>(kOuterDoorLink));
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
