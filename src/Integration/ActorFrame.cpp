#include "Integration/ActorFrame.h"
#include "Core/AutomaticDeferral.h"

namespace SuitProtocol
{
    ActorFrame::ActorFrame(StarfieldRuntime& runtime, Protocol& protocol, PlayerActivityTracker& activity,
        MotionDeferralTracker& motion, double now, bool loading, bool animationAvailable) :
        m_runtime(runtime), m_protocol(protocol), m_activity(activity), m_motion(motion), m_actor(loading ? nullptr : runtime.GetActor()),
        m_cell(m_actor && m_actor->parentCell ? m_actor->parentCell->formID : 0), m_now(now), m_loading(loading),
        m_animationAvailable(animationAvailable)
    {
        m_runtime.m_frameRoot.reset();
        m_runtime.m_samplingFrame = true;
    }

    ActorFrame::~ActorFrame()
    {
        m_runtime.m_samplingFrame = false;
        m_runtime.m_frameRoot.reset();
    }

    bool ActorFrame::ObserveActivity(bool automatic)
    {
        if (m_loading) {
            m_activity.Reset();
            return false;
        }
        const bool holdStarted = m_activity.UpdateAutomatic(m_actor != nullptr, m_actor && m_actor->combatController,
            automatic, m_now, m_runtime.Live().combatUnsealHoldSeconds);
        if (m_actor && automatic) {
            const auto& p = m_actor->data.location;
            m_motion.Observe(m_now, { p.x, p.y, p.z }, m_cell);
        }
        return holdStarted;
    }

    std::optional<InterruptReason> ActorFrame::CheckAvailability(Status& status)
    {
        const auto blocker = m_runtime.TransitionBlocker(status.OwnedSceneHandle(), m_loading);
        if (blocker && (status.active || status.helmetHoldSceneHandle)) {
            m_protocol.Interrupt(*blocker, false);
            status = m_protocol.GetStatus();
        }
        return blocker;
    }

    DeferralReason ActorFrame::AutomaticDeferral(std::optional<InterruptReason> blocker) const
    {
        return SuitProtocol::AutomaticDeferral(blocker, m_activity, m_motion, m_runtime, m_now);
    }

    VanillaEdge ActorFrame::ObserveVanilla(VanillaPresentationObserver& observer, TargetState observed)
    {
        return observer.Observe(m_protocol, m_runtime, m_runtime.Live().automaticStyle, observed);
    }

    void ActorFrame::TickProtocol(EnvironmentClass environment, std::optional<InterruptReason> blocker,
        DeferralReason deferral, double transitionAfter)
    {
        m_protocol.Tick(Context{ .nowSeconds = m_now, .environment = environment,
            .playerStable = !blocker, .inCombat = m_actor && m_actor->combatController,
            .automaticUnsealHeld = m_activity.AutomaticUnsealHeld(m_now),
            .animationAvailable = m_animationAvailable, .loading = m_loading, .deferral = deferral,
            .automaticTransitionAfter = transitionAfter, .dialogue = blocker == InterruptReason::Dialogue });
    }

    bool UpdateActorAnticipation(StarfieldRuntime& runtime, Protocol& protocol, bool& previous, bool active)
    {
        if (active == previous) return false;
        previous = active;
        if (active) protocol.Submit({ .target = TargetState::Sealed, .reason = RequestReason::AnticipatedExposure,
            .priority = Priority::MediumHigh, .style = runtime.Live().automaticStyle });
        // Only our overlay changed. Forgetting vanilla intent fabricates a
        // decision edge and discards a deliberate manual choice.
        else protocol.CancelAnticipatedExposure();
        return true;
    }
}
