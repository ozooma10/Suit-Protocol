#pragma once

#include "Core/AutoPolicy.h"
#include "Core/PlayerActivityTracker.h"
#include "Core/Protocol.h"
#include "Integration/StarfieldRuntime.h"

namespace SuitProtocol
{
    // Shared per-actor frame scope for both the player and companions.
    class ActorFrame
    {
    public:
        ActorFrame(StarfieldRuntime& runtime, Protocol& protocol, PlayerActivityTracker& activity,
            double now, double dtSeconds, const FrameUIState& ui, bool loading, bool animationAvailable);
        ~ActorFrame();
        ActorFrame(const ActorFrame&) = delete;
        ActorFrame& operator=(const ActorFrame&) = delete;

        bool ObserveActivity(bool automatic);
        std::optional<InterruptReason> CheckAvailability(Status& status);
        BusyReason ReadBusy(std::optional<InterruptReason> blocker, bool forUnseal) const;
        void ApplyAutoAction(AutoAction action, TransitionUrgency urgency = TransitionUrgency::Manual, bool socialGlance = false);
        void TickProtocol(std::optional<InterruptReason> blocker, bool breathable = true);

        RE::Actor* Actor() const { return m_actor; }
        std::uint32_t Cell() const { return m_cell; }

    private:
        StarfieldRuntime& m_runtime;
        Protocol& m_protocol;
        PlayerActivityTracker& m_activity;
        RE::Actor* m_actor;
        std::uint32_t m_cell;
        double m_now;
        double m_dtSeconds;
        FrameUIState m_ui;
        bool m_loading;
        bool m_animationAvailable;
    };
}
