#include "Integration/CompanionSession.h"
#include "Integration/PresentationPersistence.h"

namespace SuitProtocol
{
    CompanionSession::CompanionSession(const Settings& settings, bool verified, RE::Actor* actor, bool automatic) :
        m_runtime(settings, verified, actor), m_protocol(m_runtime, settings.protocol), m_style(settings.manualStyle),
        m_automaticStyle(settings.automaticStyle), m_combatHoldSeconds(settings.combatUnsealHoldSeconds), m_automatic(automatic)
    {}

    bool CompanionSession::Initialize(bool restoring)
    {
        if (!m_runtime.Initialize()) return false;
        // Restore already-owned values even if equipment changed in the save.
        if (!restoring && (!m_runtime.ActorLoaded() || !m_runtime.EquippedHelmetFitted())) return false;
        if (!PresentationPersistence::BindCompanion(ActorFormID(), m_automatic)) return false;
        REX::INFO("[Companion {:08X}] {} {} session", ActorFormID(), restoring ? "restored" : "bound",
            m_automatic ? "automatic follower" : "explicit manual");
        return true;
    }

    void CompanionSession::Tick(double nowSeconds, bool loading, bool animationAvailable, const CompanionStagger& stagger,
        std::uint32_t departureCell, FollowerState follower)
    {
        if (m_released) return;
        if (loading || !m_runtime.ActorLoaded()) {
            // Travel/loading and roster refreshes can temporarily hide the actor.
            // Preserve only the original arrival deadline; world replacement
            // explicitly discards it in DiscardRetiredWorld.
            m_cockpitArrival.Consume(0, EnvironmentClass::Unknown, nowSeconds, follower);
            m_anticipatingDeparture = false;
            if (!m_unavailable) {
                m_protocol.Tick(Context{ .nowSeconds = nowSeconds, .loading = true });
                m_runtime.ResetHairVisibilityForLoad();
                m_needsReconcile = true;
                m_vanilla.Forget();
                m_motion.Reset();
                m_activity.Reset();
            }
            m_unavailable = true;
            return;
        }
        if (m_unavailable) m_runtime.InvalidateEquippedHelmet();
        m_unavailable = false;
        m_runtime.RefreshHelmetPresentation();
        if (!m_runtime.VanillaSealed()) return;
        auto* actor = m_runtime.GetActor();
        if ((actor->IsDead() || !m_runtime.EquippedHelmetFitted()) && !m_cleanup.Requested())
            RequestRelease(CompanionReleaseReason::PresentationConflict);
        if (!m_runtime.CompanionPresentationAllowed() && !m_cleanup.Requested()) {
            REX::WARN("[Companion {:08X}] releasing: suit unavailable, hidden by native policy, or externally changed", ActorFormID());
            RequestRelease(CompanionReleaseReason::PresentationConflict);
        }
        if (m_cleanup.Requested()) {
            m_cockpitArrival.Reset();
            // Stop our scenes first. Late end events are ignored while releasing.
            m_runtime.BeginPresentationRelease();
            m_protocol.Reconcile(TargetFor(*m_runtime.VanillaSealed()));
#ifdef SUIT_PROTOCOL_TEST_HOOKS
            // Delay completion only; the real native conflict and release policy
            // still decide whether cleanup is requested. Never ship this gate.
            if (nowSeconds < m_testCleanupAfter) return;
#endif
            if (m_runtime.ReleasePresentation()) {
                m_released = PresentationPersistence::ClearCompanion(ActorFormID(), m_runtime.PresentationEpoch());
                if (m_released) REX::INFO("[Companion {:08X}] released; vanilla presentation restored", ActorFormID());
            }
            return;
        }
        const auto cell = actor->parentCell ? actor->parentCell->formID : 0;
        if (m_needsReconcile || cell != m_cell) {
            // A fresh world adopts its current policy without a fake arrival.
            // Travel within this session keeps the committed state so a changed
            // environment can perform its transition after the actor returns.
            const auto baseline = m_automatic ? TargetFor(!m_runtime.CanHideHelmet()) : TargetFor(*m_runtime.VanillaSealed());
            m_protocol.Reconcile(m_automatic && m_adopted ? m_protocol.GetStatus().stable : baseline);
            m_cell = cell;
            m_needsReconcile = false;
            m_adopted = true;
            m_vanilla.Forget();
            m_motion.Reset();
            m_anticipatingDeparture = false;
        }
        // The native hide conditions are evaluated on this actor, independently
        // of the player and of either actor's hide preference.
        const auto environment = m_runtime.CanHideHelmet() ? EnvironmentClass::Breathable : EnvironmentClass::Exposed;
        if (m_cockpitArrival.Consume(cell, environment, nowSeconds, follower)) {
            m_protocol.SealForCockpitDeparture();
            m_vanilla.Forget();
            REX::INFO("[Cockpit] companion {:08X} sealed on exposed arrival; cell={:08X} visual={}",
                ActorFormID(), cell, m_runtime.VisualSealed());
        }
        m_protocol.SetEnvironment(environment);
        auto status = m_protocol.GetStatus();
        if (!m_automatic && IsExposed(environment) && status.desired != TargetState::Sealed) {
            m_protocol.Submit(Request{ .target = TargetState::Sealed, .reason = RequestReason::UnsafeEnvironment,
                .priority = Priority::Critical, .style = AnimationStyle::Instant });
            status = m_protocol.GetStatus();
        }
        const auto blocker = m_runtime.TransitionBlocker(status.sceneHandle ? status.sceneHandle : status.helmetHoldSceneHandle);
        if (blocker && (status.active || status.helmetHoldSceneHandle)) m_protocol.Interrupt(*blocker);
        DeferralReason deferral{ DeferralReason::None };
        if (m_automatic) {
            switch (m_activity.Update(true, actor->combatController != nullptr)) {
            case PlayerActivityTracker::CombatEdge::Entered: m_activity.ArmPostCombatHold(); break;
            case PlayerActivityTracker::CombatEdge::Exited: m_activity.StartPostCombatHold(nowSeconds, m_combatHoldSeconds); break;
            default: break;
            }
            const auto& position = actor->data.location;
            m_motion.Observe(nowSeconds, { position.x, position.y, position.z }, cell);
            // NPCs normally hide the whole suit indoors. While we hold that
            // prerequisite for the helmet props, use the actor's unmodified
            // breathable/hazard conditions, never the player's environment.
            const bool anticipate = departureCell && departureCell == cell;
            if (anticipate != m_anticipatingDeparture) {
                m_anticipatingDeparture = anticipate;
                if (anticipate) m_protocol.Submit({ .target = TargetState::Sealed, .reason = RequestReason::AnticipatedExposure,
                    .priority = Priority::MediumHigh, .style = m_automaticStyle });
                // Keep vanilla's intent: only our overlay changed. Forgetting
                // it manufactured a Decision edge on every release.
                else m_protocol.CancelAnticipatedExposure();
                REX::INFO("[Departure] companion {:08X} anticipation {}", ActorFormID(), anticipate ? "started" : "released");
            }
            const auto edge = anticipate ? VanillaEdge::None :
                m_vanilla.Observe(m_protocol, m_runtime, m_automaticStyle, TargetFor(!m_runtime.CanHideHelmet()));
            if (edge == VanillaEdge::Decision) REX::INFO("[Companion {:08X}] automatic environment -> {}", ActorFormID(),
                m_runtime.CanHideHelmet() ? "UNSEALED" : "SEALED");
            if (blocker) deferral = DeferralFromInterrupt(*blocker);
            else if (m_activity.AutomaticUnsealHeld(nowSeconds)) deferral = DeferralReason::Combat;
            else if (const auto motion = m_motion.Deferral(nowSeconds); motion != DeferralReason::None) deferral = motion;
            else deferral = m_runtime.ReadBodyDeferral();
        }
        m_runtime.MaintainHelmetPresentation();
        m_runtime.TickProxyMaintenance(false);
        const auto pending = m_protocol.GetStatus().pending;
        m_protocol.Tick(Context{ .nowSeconds = nowSeconds, .environment = environment,
            .playerStable = !blocker, .inCombat = actor->combatController != nullptr,
            .automaticUnsealHeld = m_activity.AutomaticUnsealHeld(nowSeconds),
            .animationAvailable = animationAvailable, .deferral = deferral,
            .automaticTransitionAfter = m_automatic && pending ? stagger.Until(cell, pending->target) : 0.0,
            .dialogue = blocker == InterruptReason::Dialogue });
        m_runtime.TickHairVisibility(false);
    }

    void CompanionSession::RequestState(bool sealed)
    {
        if (m_cleanup.Requested() || m_needsReconcile || !m_runtime.ActorLoaded() || !m_runtime.EquippedHelmetFitted() ||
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

    void CompanionSession::ArmCockpitArrival(std::uint32_t source, double nowSeconds)
    {
        m_cockpitArrival.Arm(source, m_cell, m_automatic && m_adopted && !m_cleanup.Requested(), nowSeconds);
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
        if (m_cleanup.Requested() || m_needsReconcile || !m_runtime.AcceptsSceneEvent(event)) return;
        m_runtime.OnHelmetSceneEvent(event);
        if (event.eventType == OSF::API::SceneEventType::kCue) m_protocol.OnCue(event.sceneHandle, event.cue ? event.cue : "");
        else if (event.eventType == OSF::API::SceneEventType::kSceneEnd) m_protocol.OnSceneEnd(event.sceneHandle, event.result == 0);
    }

    void CompanionSession::ApplySettings(const LiveSettings& settings)
    {
        if (!settings.companionEnabled || settings.mode != BehaviorMode::Automatic || !settings.departureAnticipation)
            m_cockpitArrival.Reset();
        m_style = settings.manualStyle;
        m_automaticStyle = settings.automaticStyle;
        m_combatHoldSeconds = settings.combatUnsealHoldSeconds;
        m_runtime.ApplySettings(settings);
        m_protocol.SetConfig(settings.protocol);
    }

    void CompanionSession::DiscardRetiredWorld()
    {
        m_cockpitArrival.Reset();
        m_protocol.ResetForLoad();
        m_runtime.DiscardRetiredWorld();
    }

    void CompanionSession::Dump() const
    {
        const auto status = m_protocol.GetStatus();
        const auto* actor = m_runtime.GetActor();
        REX::INFO("[Companion {:08X}] phase={} desired={} scene={} hold={} loaded={} fitted={} reconcile={} releasing={} automatic={} cell={:08X} fallbacks={} holdingHelmet={} dialogueHeld={}",
            ActorFormID(), static_cast<int>(status.phase), static_cast<int>(status.desired), status.sceneHandle,
            status.helmetHoldSceneHandle, m_runtime.ActorLoaded(), m_runtime.EquippedHelmetFitted(), m_needsReconcile, m_cleanup.Requested(), m_automatic,
            actor && actor->parentCell ? actor->parentCell->formID : 0, status.automaticFallbacks, status.holdingHelmet, status.dialogueHeld);
        m_runtime.LogHelmetDiagnostics();
    }
}
