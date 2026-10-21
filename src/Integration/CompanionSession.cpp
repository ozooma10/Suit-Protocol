#include "Integration/CompanionSession.h"
#include "Integration/PresentationPersistence.h"

namespace SuitProtocol
{
    CompanionSession::CompanionSession(const Settings& settings, bool verified, RE::Actor* actor) :
        m_runtime(settings, verified, actor), m_protocol(m_runtime, settings.protocol), m_style(settings.manualStyle)
    {}

    bool CompanionSession::Initialize(bool restoring)
    {
        if (!m_runtime.Initialize()) return false;
        // Restore already-owned values even if equipment changed in the save.
        if (!restoring && (!m_runtime.ActorLoaded() || !m_runtime.EquippedHelmetFitted())) return false;
        if (!PresentationPersistence::BindCompanion(ActorFormID())) return false;
        REX::INFO("[Companion {:08X}] {} explicit manual session", ActorFormID(), restoring ? "restored" : "bound");
        return true;
    }

    void CompanionSession::Tick(double nowSeconds, bool loading, bool animationAvailable)
    {
        if (m_released) return;
        if (loading || !m_runtime.ActorLoaded()) {
            if (!m_unavailable) {
                m_protocol.Tick(Context{ .nowSeconds = nowSeconds, .loading = true });
                m_runtime.ResetHairVisibilityForLoad();
                m_needsReconcile = true;
            }
            m_unavailable = true;
            return;
        }
        if (m_unavailable) m_runtime.InvalidateEquippedHelmet();
        m_unavailable = false;
        m_runtime.RefreshHelmetPresentation();
        if (!m_runtime.VanillaSealed()) return;
        auto* actor = m_runtime.GetActor();
        if (actor->IsDead() || !m_runtime.EquippedHelmetFitted()) m_releasing = true;
        if (!m_runtime.CompanionPresentationAllowed() && !m_releasing) {
            REX::WARN("[Companion {:08X}] releasing: suit unavailable, hidden by native policy, or externally changed", ActorFormID());
            m_releasing = true;
        }
        if (m_releasing) {
            // Stop our scenes first. Late end events are ignored while releasing.
            m_runtime.BeginPresentationRelease();
            m_protocol.Reconcile(TargetFor(*m_runtime.VanillaSealed()));
            if (m_runtime.ReleasePresentation()) {
                m_released = PresentationPersistence::ClearCompanion(ActorFormID(), m_runtime.PresentationEpoch());
                if (m_released) REX::INFO("[Companion {:08X}] released; vanilla presentation restored", ActorFormID());
            }
            return;
        }
        const auto cell = actor->parentCell ? actor->parentCell->formID : 0;
        if (m_needsReconcile || cell != m_cell) {
            m_protocol.Reconcile(TargetFor(*m_runtime.VanillaSealed()));
            m_cell = cell;
            m_needsReconcile = false;
        }
        // The native hide conditions are evaluated on this actor, independently
        // of the player and of either actor's hide preference.
        const auto environment = m_runtime.CanHideHelmet() ? EnvironmentClass::Breathable : EnvironmentClass::Exposed;
        m_protocol.SetEnvironment(environment);
        auto status = m_protocol.GetStatus();
        if (IsExposed(environment) && status.desired != TargetState::Sealed) {
            m_protocol.Submit(Request{ .target = TargetState::Sealed, .reason = RequestReason::UnsafeEnvironment,
                .priority = Priority::Critical, .style = AnimationStyle::Instant });
            status = m_protocol.GetStatus();
        }
        const auto blocker = m_runtime.TransitionBlocker(status.sceneHandle ? status.sceneHandle : status.helmetHoldSceneHandle);
        if (blocker && (status.active || status.helmetHoldSceneHandle)) m_protocol.Interrupt(*blocker);
        m_runtime.MaintainHelmetPresentation();
        m_runtime.TickProxyMaintenance(false);
        m_protocol.Tick(Context{ .nowSeconds = nowSeconds, .environment = environment,
            .playerStable = !blocker, .inCombat = actor->combatController != nullptr,
            .animationAvailable = animationAvailable });
        m_runtime.TickHairVisibility(false);
    }

    void CompanionSession::RequestState(bool sealed)
    {
        if (m_releasing || m_needsReconcile || !m_runtime.ActorLoaded() || !m_runtime.EquippedHelmetFitted() ||
            !m_runtime.VanillaSealed()) {
            REX::WARN("[Companion {:08X}] request rejected: session not ready", ActorFormID());
            return;
        }
        if (!sealed && !m_runtime.CanHideHelmet()) {
            REX::WARN("[Companion {:08X}] removal rejected by the actor's native environment conditions", ActorFormID());
            return;
        }
        const auto status = m_protocol.GetStatus();
        if (m_runtime.TransitionBlocker(status.sceneHandle ? status.sceneHandle : status.helmetHoldSceneHandle)) {
            REX::WARN("[Companion {:08X}] request rejected: actor busy", ActorFormID());
            return;
        }
        m_protocol.Submit(Request{ .target = TargetFor(sealed), .reason = RequestReason::Manual,
            .priority = Priority::High, .style = m_style });
    }

    void CompanionSession::EquipmentChanged()
    {
        m_runtime.InvalidateEquippedHelmet();
        m_protocol.Interrupt(InterruptReason::EquipmentChanged);
        m_runtime.DestroyProxy();
        m_needsReconcile = true;
    }

    void CompanionSession::OnSceneEvent(const OSF::API::OSFSceneEvent& event)
    {
        if (m_releasing || m_needsReconcile || !m_runtime.AcceptsSceneEvent(event)) return;
        m_runtime.OnHelmetSceneEvent(event);
        if (event.eventType == OSF::API::SceneEventType::kCue) m_protocol.OnCue(event.sceneHandle, event.cue ? event.cue : "");
        else if (event.eventType == OSF::API::SceneEventType::kSceneEnd) m_protocol.OnSceneEnd(event.sceneHandle, event.result == 0);
    }

    void CompanionSession::ApplySettings(const LiveSettings& settings)
    {
        m_style = settings.manualStyle;
        m_runtime.ApplySettings(settings);
        m_protocol.SetConfig(settings.protocol);
    }

    void CompanionSession::DiscardRetiredWorld()
    {
        m_protocol.ResetForLoad();
        m_runtime.DiscardRetiredWorld();
    }

    void CompanionSession::Dump() const
    {
        const auto status = m_protocol.GetStatus();
        REX::INFO("[Companion {:08X}] phase={} desired={} scene={} hold={} loaded={} fitted={} reconcile={} releasing={}",
            ActorFormID(), static_cast<int>(status.phase), static_cast<int>(status.desired), status.sceneHandle,
            status.helmetHoldSceneHandle, m_runtime.ActorLoaded(), m_runtime.EquippedHelmetFitted(), m_needsReconcile, m_releasing);
        m_runtime.LogHelmetDiagnostics();
    }
}
