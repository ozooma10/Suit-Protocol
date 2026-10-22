#pragma once

#include "Core/MotionDeferralTracker.h"
#include "Core/PlayerActivityTracker.h"
#include "Core/Protocol.h"
#include "Core/VanillaPresentation.h"
#include "Integration/StarfieldRuntime.h"

namespace SuitProtocol
{
    // Shared per-actor work. Callers retain the ordering of their travel,
    // enrollment, policy and proxy phases. Root samples live only in this scope.
    class ActorFrame
    {
    public:
        ActorFrame(StarfieldRuntime& runtime, Protocol& protocol, PlayerActivityTracker& activity,
            MotionDeferralTracker& motion, double now, bool loading, bool animationAvailable);
        ~ActorFrame();
        ActorFrame(const ActorFrame&) = delete;
        ActorFrame& operator=(const ActorFrame&) = delete;

        bool ObserveActivity(bool automatic);
        std::optional<InterruptReason> CheckAvailability(Status& status);
        DeferralReason AutomaticDeferral(std::optional<InterruptReason> blocker) const;
        VanillaEdge ObserveVanilla(VanillaPresentationObserver& observer, TargetState observed);
        void TickProtocol(EnvironmentClass environment, std::optional<InterruptReason> blocker,
            DeferralReason deferral, double transitionAfter = 0.0);

        RE::Actor* Actor() const { return m_actor; }
        std::uint32_t Cell() const { return m_cell; }

    private:
        StarfieldRuntime& m_runtime;
        Protocol& m_protocol;
        PlayerActivityTracker& m_activity;
        MotionDeferralTracker& m_motion;
        RE::Actor* m_actor;
        std::uint32_t m_cell;
        double m_now;
        bool m_loading;
        bool m_animationAvailable;
    };

    bool UpdateActorAnticipation(StarfieldRuntime& runtime, Protocol& protocol, bool& previous, bool active);
}
