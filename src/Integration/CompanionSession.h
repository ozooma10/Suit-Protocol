#pragma once

#include "Core/Protocol.h"
#include "Core/CompanionStagger.h"
#include "Core/CompanionCleanup.h"
#include "Core/CockpitDeparture.h"
#include "Core/VanillaPresentation.h"
#include "Core/MotionDeferralTracker.h"
#include "Core/PlayerActivityTracker.h"
#include "Integration/StarfieldRuntime.h"

namespace SuitProtocol
{
    // One independent actor, selected automatically or explicitly for diagnostics.
    // All entry points run in the engine frame drain, including scene callbacks.
    class CompanionSession
    {
    public:
        CompanionSession(const LiveSettings& settings, bool verified, HelmetVariation& variation, RE::Actor* actor, bool automatic = false);
        bool Initialize(bool restoring);
        void Tick(double nowSeconds, bool loading, bool animationAvailable, const CompanionStagger& stagger,
            std::uint32_t departureCell, FollowerState follower, const Status& player, std::optional<Request> manualCommand);
        void RequestState(bool sealed);
        void EquipmentChanged();
        void OnSceneEvent(const OSF::API::OSFSceneEvent& event);
        void ApplySettings(const LiveSettings& settings);
        void ArmCockpitArrival(std::uint32_t source, double nowSeconds);
        // Selection/settings cleanup may enroll again once restored. Explicit
        // release and native presentation conflicts suppress reacquisition.
        void RequestRelease(CompanionReleaseReason reason) { m_cleanup.Request(reason); m_cockpitArrival.Reset(); }
        bool ReleaseComplete() const { return m_released; }
        std::uint32_t SuppressedActorAfterRelease() const
        { return m_released ? m_cleanup.SuppressedActor(ActorFormID(), m_automatic) : 0; }
        bool AwaitingRoster(double now, bool enabled, bool loading, FollowerState state)
        { return m_automatic && m_rosterRecovery.Awaiting(now, enabled, loading, state); }
        bool Automatic() const { return m_automatic; }
        void DiscardRetiredWorld();
        std::uint32_t ActorFormID() const { return m_runtime.ActorFormID(); }
        void Dump() const;
        // Test-hook builds only; the gate it sets is compiled out of production.
        void TestDelayCleanup(double until) { m_testCleanupAfter = until; }

    private:
        StarfieldRuntime m_runtime;
        Protocol m_protocol;
        VanillaPresentationObserver m_vanilla;
        MotionDeferralTracker m_motion;
        PlayerActivityTracker m_activity;
        DeferralReason m_loggedDeferral{ DeferralReason::None };
        bool m_automatic{};
        ManualCompanionFollow m_manualFollow;
        bool m_adopted{};
        std::uint32_t m_cell{};
        EnvironmentIdentity m_policyIdentity{};
        bool m_needsReconcile{ true };
        bool m_unavailable{};
        FollowerRecovery m_rosterRecovery;
        CompanionCleanup m_cleanup;
        bool m_released{};
        bool m_anticipatingDeparture{};
        CompanionCockpitArrival m_cockpitArrival;
        double m_testCleanupAfter{};
    };
}
