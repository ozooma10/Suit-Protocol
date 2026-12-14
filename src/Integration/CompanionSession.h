#pragma once

#include "Core/AirlockCycle.h"
#include "Core/AutoPolicy.h"
#include "Core/CompanionCleanup.h"
#include "Core/CompanionStagger.h"
#include "Core/FollowerDiscovery.h"
#include "Core/HelmetStateReport.h"
#include "Core/PlayerActivityTracker.h"
#include "Core/Protocol.h"
#include "Integration/StarfieldRuntime.h"

namespace SuitProtocol
{
    // One independent actor, selected automatically or explicitly for diagnostics.
    // All entry points run in the engine frame drain, including scene callbacks.
    class CompanionSession
    {
    public:
        CompanionSession(const LiveSettings& settings, HelmetVariation& variation, RE::Actor* actor, bool automatic = false);
        bool Initialize();
        void Tick(double nowSeconds, const FrameUIState& ui, bool loading, bool animationAvailable,
            const CompanionStagger& stagger, std::size_t proximityRank, bool airlockSealing, bool loadDoorSealing,
            FollowerState follower, const Status& player, std::optional<Request> manualCommand,
            const ActorPlace& playerPlace, bool playerExposedExterior, std::optional<TargetState> playerOverride);
        void TickPaused(double nowSeconds, const FrameUIState& ui, bool animationAvailable);
        void RequestState(bool sealed);
        void EquipmentChanged();
        bool OnSceneEvent(const OSF::API::OSFSceneEvent& event);
        void ApplySettings(const LiveSettings& settings);
        void RequestRelease(CompanionReleaseReason reason)
        {
            m_cleanup.Request(reason);
            m_runtime.BeginPresentationRelease();
        }
        bool ReleaseComplete() const { return m_released; }
        std::uint32_t SuppressedActorAfterRelease() const
        { return m_released ? m_cleanup.SuppressedActor(ActorFormID(), m_automatic) : 0; }
        bool AwaitingRoster(double now, bool enabled, bool loading, FollowerState state)
        { return m_automatic && m_rosterRecovery.Awaiting(now, enabled, loading, state); }
        bool Automatic() const { return m_automatic; }
        bool NeedsManualFollowRank() const noexcept { return m_manualFollow.NeedsRank(); }
        HelmetStateReport HelmetState() const
        {
            return ReportHelmetState(m_protocol.GetStatus(), !m_released && !m_unavailable &&
                m_runtime.HasEquippedHelmet() && !m_runtime.HelmetPresentationExcluded());
        }
        void DiscardRetiredWorld(DetachedActorVisuals* outVisuals = nullptr);
        std::uint32_t ActorFormID() const { return m_runtime.ActorFormID(); }
        RE::Actor* LoadedActor() const { return m_runtime.ActorLoaded() ? m_runtime.GetActor() : nullptr; }
        void Dump() const;

    private:
        StarfieldRuntime m_runtime;
        Protocol m_protocol;
        AutoPolicy m_autoPolicy;
        PlayerActivityTracker m_activity;
        BusyReason m_loggedBusy{ BusyReason::None };
        bool m_automatic{};
        ManualCompanionFollow m_manualFollow;
        bool m_adopted{};
        PlaceTracker m_place;
        bool m_needsReconcile{ true };
        bool m_unavailable{};
        FollowerRecovery m_rosterRecovery;
        StaleAirlockGuard m_staleAirlock;
        CompanionCleanup m_cleanup;
        bool m_released{};
    };
}
