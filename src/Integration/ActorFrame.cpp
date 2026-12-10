#include "Integration/ActorFrame.h"

namespace SuitProtocol
{
    ActorFrame::ActorFrame(StarfieldRuntime& runtime, Protocol& protocol, PlayerActivityTracker& activity,
        double now, double dtSeconds, const FrameUIState& ui, bool loading, bool animationAvailable) :
        m_runtime(runtime), m_protocol(protocol), m_activity(activity), m_actor(loading ? nullptr : runtime.GetActor()),
        m_cell(m_actor && m_actor->parentCell ? m_actor->parentCell->formID : 0), m_now(now), m_dtSeconds(dtSeconds), m_ui(ui), m_loading(loading),
        m_animationAvailable(animationAvailable)
    {
        m_ui.loading |= loading;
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
        return m_activity.UpdateAutomatic(m_actor != nullptr, m_actor && m_actor->combatController,
            automatic, m_now, kPostCombatCalmSeconds);
    }

    std::optional<InterruptReason> ActorFrame::CheckAvailability(Status& status)
    {
        auto blocker = m_runtime.TransitionBlocker(status.OwnedSceneHandle(), m_ui);
        if (blocker && (status.active || status.helmetHoldSceneHandle)) {
            m_protocol.Interrupt(*blocker, false);
            status = m_protocol.GetStatus();
            if (*blocker == InterruptReason::CameraChanged && status.active && status.redirecting) {
                blocker.reset();
            }
        }
        return blocker;
    }

    BusyReason ActorFrame::ReadBusy(std::optional<InterruptReason> blocker, bool forUnseal) const
    {
        if (blocker) return BusyFromInterrupt(*blocker);
        if (forUnseal && m_activity.AutomaticUnsealHeld(m_now)) return BusyReason::Combat;
        return m_runtime.ReadBodyBusy();
    }

    void ActorFrame::ApplyAutoAction(AutoAction action, TransitionUrgency urgency, bool socialGlance)
    {
        switch (action) {
        case AutoAction::None: break;
        case AutoAction::AnimateSeal:
            m_protocol.Submit(Request{
                .target = TargetState::Sealed,
                .kind = RequestKind::Automatic,
                .urgency = urgency,
                .socialGlance = socialGlance
            });
            break;
        case AutoAction::AnimateUnseal:
            m_protocol.Submit(Request{
                .target = TargetState::Unsealed,
                .kind = RequestKind::Automatic,
                .urgency = urgency,
                .socialGlance = socialGlance
            });
            break;
        case AutoAction::SnapSeal:
            m_protocol.Snap(TargetState::Sealed);
            break;
        case AutoAction::SnapUnseal:
            m_protocol.Snap(TargetState::Unsealed);
            break;
        }
    }

    void ActorFrame::TickProtocol(std::optional<InterruptReason> blocker, bool breathable)
    {
        const auto status = m_protocol.GetStatus();
        const bool holdingUnseal = status.active && status.committed && status.holdingHelmet &&
            status.active->target == TargetState::Unsealed;
        const auto dwell = m_runtime.SampleCarryDwellContext(m_now, m_ui, m_loading, breathable, holdingUnseal);
        m_protocol.Tick(Context{
            .loading = m_loading,
            .playerStable = !blocker,
            .animationAvailable = m_animationAvailable,
            .dialogue = blocker == InterruptReason::Dialogue,
            .photoMode = blocker == InterruptReason::PhotoMode,
            .dtSeconds = m_dtSeconds,
            .carryDwell = dwell
        });
    }
}
