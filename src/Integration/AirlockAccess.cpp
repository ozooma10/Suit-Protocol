#include "Integration/AirlockAccess.h"
#include "Integration/ReferenceState.h"
#include "Profiling/Profile.h"

#include <cmath>

namespace SuitProtocol::AirlockAccess
{
    namespace
    {
        // Starfield.esm forms named by SuitProtocolAirlock.psc / SQ_Airlock.
        constexpr std::uint32_t kChamberTrigger = 0x00046611; // SQ_Airlock_Doorway_Volume
        constexpr std::uint32_t kInsideTrigger = 0x00046612;  // SQ_Airlock_Inside_Volume
        constexpr std::uint32_t kAirlockQuest = 0x00046617;   // SQ_Airlock
        constexpr std::uint32_t kInnerDoorLink = 0x00046615;
        constexpr std::uint32_t kOuterDoorLink = 0x00046616;
        constexpr float kActivationSearchMetres = 12.0F;
        constexpr float kChamberReachMetres = 20.0F;
        constexpr float kVolumeReachMetres = 60.0F;
        constexpr float kClearPathMaxMetres = 40.0F;
        constexpr float kClearPathEyeHeightMetres = 1.35F;
        constexpr float kClearPathInsetMetres = 0.15F;
        constexpr float kClearPathRadiusMetres = 0.06F;

        // Verified 1.16.244 PlayerCamera::CheckCameraCollision (RVA 0x1e8dc20, ID 113412).
        // Sweeps a Havok camera sphere against solid world geometry (walls, closed doors, glass).
        using CheckCameraCollision_t = bool (*)(
            RE::PlayerCamera*   camera,
            const RE::NiPoint3* start,
            RE::NiPoint3*       inOutEnd,
            float               sphereRadius,
            void**              outHitRef,
            const RE::NiPoint3* midPoint,
            float               minDist);

        bool CellHasOccupiedAirlockVolume(RE::TESObjectCELL* cell, RE::Actor& actor)
        {
            if (!cell || !cell->IsAttached()) return false;
            bool occupied = false;
            constexpr float maxDistSq = kVolumeReachMetres * kVolumeReachMetres;
            cell->ForEachReference([&](const RE::NiPointer<RE::TESObjectREFR>& reference) {
                if (!reference || reference->IsDeleted() || reference->IsDisabled()) {
                    return RE::BSContainer::ForEachResult::kContinue;
                }
                const float distSq = reference->data.location.GetSquaredDistance(actor.data.location);
                if (!(distSq <= maxDistSq)) return RE::BSContainer::ForEachResult::kContinue;
                const auto base = reference->GetBaseObject();
                if (!base || (base->formID != kChamberTrigger && base->formID != kInsideTrigger)) {
                    return RE::BSContainer::ForEachResult::kContinue;
                }
                if (ReferenceState::IsInTrigger(*reference, actor)) {
                    occupied = true;
                    return RE::BSContainer::ForEachResult::kStop;
                }
                return RE::BSContainer::ForEachResult::kContinue;
            });
            return occupied;
        }

        bool HasClearPhysicalPath(RE::Actor& player, RE::Actor& companion)
        {
            static const REL::Relocation<CheckCameraCollision_t> checkCollision{ REL::ID(113412) };
            auto* camera = RE::PlayerCamera::GetSingleton();
            if (!camera || !checkCollision.address()) return false;

            const RE::NiPoint3 start{
                player.data.location.x,
                player.data.location.y,
                player.data.location.z + kClearPathEyeHeightMetres
            };
            const RE::NiPoint3 end{
                companion.data.location.x,
                companion.data.location.y,
                companion.data.location.z + kClearPathEyeHeightMetres
            };
            if (!std::isfinite(start.x) || !std::isfinite(start.y) || !std::isfinite(start.z) ||
                !std::isfinite(end.x) || !std::isfinite(end.y) || !std::isfinite(end.z)) {
                return false;
            }
            const float dx = end.x - start.x;
            const float dy = end.y - start.y;
            const float dz = end.z - start.z;
            const float dist = std::sqrt(dx * dx + dy * dy + dz * dz);
            if (!std::isfinite(dist) || dist > kClearPathMaxMetres) return false;
            if (dist <= 0.05F) return true;

            RE::NiPoint3 sweepStart = start;
            RE::NiPoint3 sweepEnd = end;
            float radius = kClearPathRadiusMetres;
            if (dist > 3.0F * kClearPathInsetMetres) {
                const float inv = kClearPathInsetMetres / dist;
                sweepStart = { start.x + dx * inv, start.y + dy * inv, start.z + dz * inv };
                sweepEnd = { end.x - dx * inv, end.y - dy * inv, end.z - dz * inv };
            } else {
                radius = 0.03F;
            }
            void* hitRef = nullptr;
            return !checkCollision(camera, &sweepStart, &sweepEnd, radius, &hitRef, nullptr, 0.0F);
        }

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
                if (!reference || reference->IsDeleted() || reference->IsDisabled()) return RE::BSContainer::ForEachResult::kContinue;
                // Acquiring the base touches its reference count. Only references
                // close enough to replace the current chamber need that lookup.
                const float distSq = reference->data.location.GetSquaredDistance(player.data.location);
                if (!(distSq <= bestSq)) return RE::BSContainer::ForEachResult::kContinue;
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

    bool IsStaleAirlockInteriorCompanion(RE::Actor& player, RE::Actor& companion)
    {
        SP_PROFILE_SCOPE("Airlock.StaleCompanionCheck");
        if (!player.parentCell || !companion.parentCell) return false;
        if (CellHasOccupiedAirlockVolume(companion.parentCell, companion)) return false;
        if (player.parentCell != companion.parentCell &&
            CellHasOccupiedAirlockVolume(player.parentCell, companion)) {
            return false;
        }
        return HasClearPhysicalPath(player, companion);
    }

    bool ClearStaleInsideAirlock(RE::Actor& actor)
    {
        auto* quest = RE::TESForm::LookupByID<RE::TESQuest>(kAirlockQuest);
        auto* game = RE::GameVM::GetSingleton();
        auto* vm = game ? game->GetVM() : nullptr;
        if (!quest || !vm) return false;
        const auto& handles = vm->GetObjectHandlePolicy();
        const auto handle = handles.GetHandleForObject(static_cast<std::uint32_t>(quest->GetFormType()), quest);
        if (handle == handles.EmptyHandle()) return false;
        RE::BSTSmartPointer<RE::BSScript::Object> object;
        if (!vm->FindBoundObject(handle, "SQ_Airlock_QuestScript", false, object, true) || !object) return false;
        return vm->DispatchMethodCall(object, "RemoveActorFromInsideActorsAlias",
            [target = &actor](RE::BSScrapArray<RE::BSScript::Variable>& args) {
                args.resize(1);
                RE::BSScript::PackVariable(args[0], target);
                return true;
            }, RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor>(), 0);
    }
}
