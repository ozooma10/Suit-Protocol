#include "RuntimeService.h"
#include "Integration/HelmetGripRuntime.h"
#include "Integration/FirstPersonHelmet.h"
#include "Integration/PapyrusDispatch.h"
#include "Core/AutomaticDeferral.h"
#include "Integration/ActorFrame.h"
#include "Core/DiagnosticNames.h"

#include "Integration/OSFEngineAPI.h"
#include "Integration/PresentationPersistence.h"
#include "Integration/AirlockAccess.h"
#include "Integration/DepartureAccess.h"
#include "RE/M/Main.h"
#include "Util/Clock.h"
#include "Util/FrameProfiler.h"

#include <array>
#include <cmath>
#include <memory>
#include "Core/Types.h"

// Departure, airlock and cockpit sightings, vanilla presentation, automatic
// deferral and environment evidence for RuntimeService.
namespace SuitProtocol
{
    // Scan the current cell's loaded references on Animation's frame drain.
    // Keep only scalar identity/range; no reference survives the cell read lock.
    RuntimeService::DepartureSighting RuntimeService::DepartureTarget() const
    {
        constexpr float kNominationMetres{ 6.0F };
        auto* player = RE::PlayerCharacter::GetSingleton();
        auto* cell = player ? player->parentCell : nullptr;
        if (!cell || !cell->IsInterior()) return {};
        FrameProfiler::Scope scope{ PerfZone::DepartureScan };
        DepartureSighting nearest{}, current{};
        const auto origin = player->data.location;
        std::uint64_t references{}, bases{};
        cell->ForEachReference([&](const RE::NiPointer<RE::TESObjectREFR>& door) {
            if constexpr (kTestHooks) ++references;
            // Most references in a populated interior cannot be nominated.
            // Reject them before GetBaseObject's owning NiPointer copy (and
            // its atomic refcount traffic). Keep nearby bases retained, and
            // re-read every reference on every scan: doors can move/unlock.
            if (door->parentCell != cell) return RE::BSContainer::ForEachResult::kContinue;
            const auto& location = door->data.location;
            const std::array offset{ location.x - origin.x, location.y - origin.y, location.z - origin.z };
            const float squared = offset[0] * offset[0] + offset[1] * offset[1] + offset[2] * offset[2];
            if (!(squared <= kNominationMetres * kNominationMetres)) return RE::BSContainer::ForEachResult::kContinue;
            if constexpr (kTestHooks) ++bases;
            const auto base = door->GetBaseObject();
            if (!base || !base->Is(RE::FormType::kDOOR) || door->IsDeleted() || door->IsDisabled())
                return RE::BSContainer::ForEachResult::kContinue;
            const auto* extras = door->extraDataList.get();
            if (!extras || !extras->HasType(RE::ExtraDataType::kTeleport)) return RE::BSContainer::ForEachResult::kContinue;
            const auto* lock = extras->GetByType<RE::ExtraLock>();
            if (lock && lock->lock && lock->lock->IsLocked()) return RE::BSContainer::ForEachResult::kContinue;
            const DepartureSighting candidate{ door->formID, std::sqrt(squared), offset };
            if (!nearest.door || candidate.metres < nearest.metres) nearest = candidate;
            if (candidate.door == m_departure.Door()) current = candidate;
            return RE::BSContainer::ForEachResult::kContinue;
        });
        if constexpr (kTestHooks) FrameProfiler::Get().CountDepartureScan(references, bases);
        // Avoid switching back and forth between adjacent doors at equal range.
        return current.door && current.metres <= nearest.metres + 0.5F ? current : nearest;
    }

    // A player standing still cannot earn an approach and cannot bring a new
    // door into range, so re-measure the last scan's door instead of walking
    // every loaded reference. Rescan after movement, and once a second for
    // doors that lock, disable or disappear while the player waits.
    RuntimeService::DepartureSighting RuntimeService::SightDeparture(double nowSeconds)
    {
        constexpr float kStillMetres{ 0.05F };
        auto* player = RE::PlayerCharacter::GetSingleton();
        if (!player) return {};
        const auto& location = player->data.location;
        const std::array position{ location.x, location.y, location.z };
        const auto cell = player->parentCell ? player->parentCell->formID : 0;
        auto& scan = m_departureScan;
        const std::array moved{ position[0] - scan.origin[0], position[1] - scan.origin[1], position[2] - scan.origin[2] };
        if (cell && cell == scan.cell && nowSeconds < scan.refreshAt && std::hypot(moved[0], moved[1], moved[2]) < kStillMetres) {
            auto sighting = scan.sighting;
            if (!sighting.door) return sighting;
            for (std::size_t axis = 0; axis < 3; ++axis) sighting.toDoor[axis] -= moved[axis];
            sighting.metres = std::hypot(sighting.toDoor[0], sighting.toDoor[1], sighting.toDoor[2]);
            return sighting;
        }
        scan = { cell, position, DepartureTarget(), nowSeconds + 1.0 };
        return scan.sighting;
    }


    void RuntimeService::ObserveDeparture(double nowSeconds, bool loading)
    {
        if (loading || m_settings.mode != BehaviorMode::Automatic || !m_runtime->CanHideHelmet()) {
            m_departure.Reset();
            m_nextDepartureScanAt = 0.0;
            m_departureScan = {};
            return;
        }
        const auto sourceCell = m_evidence.Identity().cellFormID;
        if (nowSeconds >= m_nextDepartureScanAt || sourceCell != m_departure.Cell()) {
            m_nextDepartureScanAt = nowSeconds + 0.2;
            const auto sighting = SightDeparture(nowSeconds);
            m_departure.Observe(sourceCell, sighting.door, sighting.toDoor, nowSeconds);
        }
        const auto token = m_departure.Poll(nowSeconds);
        if (!token) return;
        const auto cell = m_departure.Cell(), door = m_departure.Door();
        const auto native = DepartureAccess::Accessible(cell, door);
        if (native.has_value() != m_nativeDeparture) {
            REX::INFO("[Departure] door check source -> {}", native ? "native" : "Papyrus");
            m_nativeDeparture = native.has_value();
        }
        if (native) {
            DepartureReport answer{ *token, cell, door, *native, true };
            if constexpr (kTestHooks) m_nativeDepartureAnswer = answer;
            Handle(answer, CommandContext{ false, nowSeconds });
            if constexpr (!kTestHooks) return;
        }
        const bool sent = DispatchStatic("SuitProtocolDeparture", "Poll", *token, cell, door);
        if (!sent && !native) m_departure.Complete(*token, cell, door, 0, EnvironmentClass::Unknown, nowSeconds);
    }

    void RuntimeService::QueryAirlock(const AirlockCycle::Query& query)
    {
        if (query.activation) REX::INFO("[Airlock] checking activation {:08X} in cell {:08X}", query.activation, query.cell);
        std::vector<std::uint32_t> companions;
        for (const auto& [id, session] : m_companions) companions.push_back(id);
        const auto native = AirlockAccess::Read(query.cell, query.activation, query.volume, companions);
        if (native.has_value() != m_nativeAirlock) {
            REX::INFO("[Airlock] chamber check source -> {}", native ? "native" : "Papyrus");
            m_nativeAirlock = native.has_value();
        }
        if (native) {
            AirlockReport answer{ query.token, query.cell, *native, true };
            if constexpr (kTestHooks) m_nativeAirlockAnswer = answer;
            Handle(answer, CommandContext{ false, Util::NowSeconds() });
            if constexpr (!kTestHooks) return;
        }
        const bool sent = DispatchStatic("SuitProtocolAirlock", "Poll", query.token, query.cell, query.activation, query.volume, companions);
        if (!sent && !native) m_airlock.Complete(query.token, query.cell, {}, EnvironmentClass::Unknown, false, false, Util::NowSeconds());
    }

    void RuntimeService::ObserveCockpit(double nowSeconds, bool loading)
    {
        const bool enabled = !loading && m_settings.mode == BehaviorMode::Automatic;
        // Only this thread writes the sample, so an already-cleared one needs
        // no lock: outside the takeoff menu this runs every frame, and Papyrus
        // replies and engine events enqueue under the same lock.
        const auto clearSample = [this]() {
            if (!m_cockpitSampleEpoch && !m_nextCockpitProbeAt) return;
            std::scoped_lock lock{ m_commandLock };
            m_cockpitSample = {};
            m_cockpitSampleEpoch = 0;
            m_nextCockpitProbeAt = 0.0;
        };
        if (!enabled) {
            m_cockpitTransit.Reset();
            clearSample();
            return;
        }
        auto* player = RE::PlayerCharacter::GetSingleton();
        const auto* middle = player && player->currentProcess ? player->currentProcess->middleHigh : nullptr;
        auto* ui = RE::UI::GetSingleton();
        const bool seated = middle && (middle->currentFurniture || middle->occupiedFurniture);
        static const RE::BSFixedString takeoffMenu{ "TakeoffMenu" };
        if (!seated || !ui || !ui->IsMenuOpen(takeoffMenu)) {
            clearSample();
            return;
        }
        if (nowSeconds < m_nextCockpitProbeAt) return;
        m_nextCockpitProbeAt = nowSeconds + 0.2;
        const auto epoch = m_commandEpoch.load(std::memory_order_acquire);
        const auto destination = m_runtime->ProbeCockpitDestination();
        const auto identity = m_runtime->ReadEnvironmentIdentity();
        std::scoped_lock lock{ m_commandLock };
        m_cockpitSample = { identity.cellFormID, identity.shipFormID, destination.door, destination.cell,
            destination.environment, nowSeconds };
        m_cockpitSampleEpoch = epoch;
    }

    void RuntimeService::UpdateDeparture(double nowSeconds)
    {
        const bool active = m_settings.mode == BehaviorMode::Automatic &&
            (m_departure.Active(nowSeconds) || m_airlock.Active(nowSeconds) ||
                m_cockpitTransit.Waiting(m_evidence.Identity().cellFormID, nowSeconds));
        if (!UpdateActorAnticipation(*m_protocol, m_anticipatingDeparture, active)) return;
        REX::INFO("[Departure] player anticipation {}", active ? "started" : "released");
    }

    // Automatic mode's trigger: vanilla's preference plus environment rules, performed as
    // motion. Also supplies the weakest breathable evidence.
    void RuntimeService::ObserveVanillaPresentation(ActorFrame& frame, const Status& status)
    {
        if (status.active) return; // Scene cues own visibility during motion.
        const auto policy = m_runtime->VanillaSealed();
        if (!policy) return;
        const auto observed = TargetFor(*policy);
        if (observed == status.stable && std::exchange(m_confirmEnvironmentFromAdoption, false) && !IsSealed(observed)) {
            m_evidence.SetVanillaBreathableEvidence(true);
            ReclassifyEnvironment();
            REX::INFO("[Policy] reconciled vanilla hide state supplied breathable evidence");
        }

        const auto edge = frame.ObserveVanilla(m_vanilla, observed);
        if (edge == VanillaEdge::None) return;
        m_confirmEnvironmentFromAdoption = false;
        m_evidence.SetVanillaBreathableEvidence(!IsSealed(observed));
        ReclassifyEnvironment();
        // Vanilla may rewrite its decision every frame; report that once.
        if (edge == VanillaEdge::Decision || !m_vanillaReassertLogged) {
            REX::INFO("[Policy] vanilla {} {}; performing it as automatic motion", edge == VanillaEdge::Decision ? "decided" : "reasserted",
                EnumName(observed, kTargetNames));
        }
        m_vanillaReassertLogged = edge == VanillaEdge::Reasserted;
    }

    void RuntimeService::ForgetVanillaDecision()
    {
        m_vanilla.Forget();
        m_motion.Reset();
        m_doorTransit.Reset();
    }

    // Every reason automatic motion should wait, in DESIGN.md order. A helmet
    // that cannot be carried comes first: waiting cannot fix it, so the protocol
    // yields to the instant swap at once. Unfitted helmets still animate, as
    // manual toggles do.
    DeferralReason RuntimeService::ReadAutomaticDeferral(std::optional<InterruptReason> blocker, double nowSeconds)
    {
        if (m_doorTransit.Waiting(m_evidence.Identity().cellFormID, nowSeconds)) return DeferralReason::Loading;
        if (blocker == InterruptReason::Loading) return DeferralReason::Loading;
        if (!m_runtime->EquippedHelmetCarriable()) return DeferralReason::NoFittedProfile;
        return AutomaticDeferral(blocker, m_activity, m_motion, *m_runtime, nowSeconds);
    }

    void RuntimeService::LogDeferral(DeferralReason deferral, bool pending)
    {
        if (deferral == m_loggedDeferral) return;
        if (deferral != DeferralReason::None) REX::INFO("[Automatic] motion waiting for a clean moment: {}", EnumName(deferral, kDeferralNames));
        else if (pending) REX::INFO("[Automatic] clean moment after {}", EnumName(m_loggedDeferral, kDeferralNames));
        m_loggedDeferral = deferral;
    }

    void RuntimeService::ApplyEnvironmentClassification(const EnvironmentClassification& classification)
    {
        const bool environmentChanged = m_environmentClass != classification.environment;
        if (!environmentChanged && m_environmentSource == classification.source) return;
        m_environmentClass = classification.environment;
        m_environmentSource = classification.source;
        m_protocol->SetEnvironment(m_environmentClass);
        REX::INFO("[Environment] classification -> {} source={}", EnumName(m_environmentClass, kEnvironmentNames),
            EnumName(m_environmentSource, kEnvironmentSourceNames));
        if (!environmentChanged || !IsExposed(m_environmentClass)) return;

        // Both modes mirror the vanilla rule as an exposure request, so the
        // equip plays on the exposed side, defers, or falls back to the
        // instant swap. The real helmet is equipped throughout, so this is
        // presentation only. In Automatic mode it also backstops a vanilla
        // show that the committed write-back masked, and merges with the
        // observed decision.
        m_protocol->Submit(Request{ .target = TargetState::Sealed, .kind = RequestKind::Exposure });
    }

    void RuntimeService::UpdateEnvironmentProbe(const EnvironmentProbe& probe, bool identityChanged)
    {
        if (identityChanged) {
            if (const auto& previous = m_evidence.Identity(); previous != EnvironmentIdentity{}) {
                REX::INFO("[Environment] identity changed cell {:08X}->{:08X} location {:08X}->{:08X} ship {:08X}->{:08X}; invalidating prior evidence",
                    previous.cellFormID, probe.identity.cellFormID, previous.locationFormID, probe.identity.locationFormID, previous.shipFormID,
                    probe.identity.shipFormID);
            }
            // Vanilla re-decides on area changes, possibly with the value the
            // committed write-back already holds; that write is invisible.
            m_vanilla.Forget();
        }
        m_evidence.UpdateProbe(probe, identityChanged);
        ReclassifyEnvironment();
    }

    void RuntimeService::ResetEnvironmentEvidence()
    {
        m_evidence.Reset();
        ApplyEnvironmentClassification({});
    }
}
