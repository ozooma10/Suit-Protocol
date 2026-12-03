#include "Integration/CompanionSession.h"
#include "Integration/PresentationPersistence.h"
#include "Integration/ActorFrame.h"
#include "Integration/RuntimeServiceTestHooks.h"
#include "Core/DiagnosticNames.h"

namespace SuitProtocol
{
    CompanionSession::CompanionSession(const LiveSettings& settings, bool verified, HelmetVariation& variation, RE::Actor* actor, bool automatic) :
        m_runtime(settings, verified, variation, actor), m_protocol(m_runtime, ProtocolConfig{}, Protocol::Actor::Companion),
        m_automatic(automatic)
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
        std::uint32_t departureCell, FollowerState follower, const Status& player, std::optional<Request> manualCommand)
    {
        if (m_released) return;
        ActorFrame frame{ m_runtime, m_protocol, m_activity, m_motion, nowSeconds, loading, animationAvailable };
        if (loading || !m_runtime.ActorLoaded()) {
            m_manualFollow.Reset();
            // Travel/loading and roster refreshes can temporarily hide the actor.
            // Preserve only the original arrival deadline; world replacement
            // explicitly discards it in DiscardRetiredWorld.
            m_cockpitArrival.Consume(0, EnvironmentClass::Unknown, nowSeconds, follower);
            m_anticipatingDeparture = false;
            if (!m_unavailable) {
                m_loggedDeferral = DeferralReason::None;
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
        const auto cell = frame.Cell();
        const auto identity = m_runtime.ReadEnvironmentIdentity();
        m_runtime.RefreshHelmetPresentation(nowSeconds, m_needsReconcile || identity != m_policyIdentity ||
            HelmetPolicyCadence::NeedsFreshPolicy(m_protocol.GetStatus()) || m_cleanup.Requested() ||
            manualCommand || m_manualFollow.Pending() || departureCell || m_anticipatingDeparture);
        m_policyIdentity = identity;
        if (!m_runtime.VanillaSealed()) return;
        auto* actor = frame.Actor();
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
            // Delay completion only; the real native conflict and release policy
            // still decide whether cleanup is requested. Compiled out of production.
            if constexpr (kTestHooks) if (nowSeconds < m_testCleanupAfter) return;
            if (m_runtime.ReleasePresentation()) {
                m_released = PresentationPersistence::ClearCompanion(ActorFormID(), m_runtime.PresentationEpoch());
                if (m_released) REX::INFO("[Companion {:08X}] released; vanilla presentation restored", ActorFormID());
            }
            return;
        }
        const bool automaticPolicy = m_automatic && m_runtime.Mode() == BehaviorMode::Automatic;
        if (m_needsReconcile || cell != m_cell) {
            // A fresh world adopts its current policy without a fake arrival.
            // Travel within this session keeps the committed state so a changed
            // environment can perform its transition after the actor returns.
            auto baseline = TargetFor(*m_runtime.VanillaSealed());
            if (m_automatic) {
                baseline = m_adopted ? m_protocol.GetStatus().stable : TargetFor(!m_runtime.CanHideHelmet());
                if (!automaticPolicy && !m_adopted && m_runtime.CanHideHelmet()) baseline = player.stable;
            }
            m_protocol.Reconcile(baseline);
            m_manualFollow.Reset();
            // The toggle may have happened while the roster or actor's 3D was
            // unavailable. On return, follow only the player's current choice.
            if (m_automatic && !automaticPolicy && !manualCommand && player.manualOverride) {
                manualCommand = Request{ .target = *player.manualOverride, .kind = RequestKind::Manual,
                    .instant = player.pending && player.pending->instant };
            }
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
        if (!automaticPolicy && IsExposed(environment) && status.desired != TargetState::Sealed) {
            m_protocol.Submit(Request{ .target = TargetState::Sealed, .kind = RequestKind::Exposure });
            status = m_protocol.GetStatus();
        }
        const auto blocker = frame.CheckAvailability(status);
        DeferralReason deferral{ DeferralReason::None };
        if (m_automatic) frame.ObserveActivity(true);
        if (automaticPolicy) {
            // NPCs normally hide the whole suit indoors. While we hold that
            // prerequisite for the helmet props, use the actor's unmodified
            // breathable/hazard conditions, never the player's environment.
            const bool anticipate = departureCell && departureCell == cell;
            if (UpdateActorAnticipation(m_protocol, m_anticipatingDeparture, anticipate)) {
                REX::INFO("[Departure] companion {:08X} anticipation {}", ActorFormID(), anticipate ? "started" : "released");
            }
            const auto edge = anticipate ? VanillaEdge::None :
                frame.ObserveVanilla(m_vanilla, TargetFor(!m_runtime.CanHideHelmet()));
            if (edge == VanillaEdge::Decision) REX::INFO("[Companion {:08X}] automatic environment -> {}", ActorFormID(),
                m_runtime.CanHideHelmet() ? "UNSEALED" : "SEALED");
        } else if (m_automatic && follower == FollowerState::Following) {
            if (manualCommand) m_manualFollow.Queue(*manualCommand);
            if (auto request = m_manualFollow.TakeReady(nowSeconds, player, status, m_runtime.CanHideHelmet()))
                m_protocol.Submit(*request);
        }
        const auto pending = m_protocol.GetStatus().pending;
        if (m_automatic && pending && IsAutomaticRequest(*pending) && !status.active) {
            deferral = frame.AutomaticDeferral(blocker);
            if (deferral != DeferralReason::None && deferral != m_loggedDeferral)
                REX::INFO("[Companion {:08X}] waiting to go {}: {}", ActorFormID(),
                    EnumName(pending->target, kTargetNames), EnumName(deferral, kDeferralNames));
        }
        m_loggedDeferral = deferral;
        m_runtime.MaintainHelmetPresentation();
        m_runtime.TickProxyMaintenance(false);
        frame.TickProtocol(environment, blocker, deferral,
            automaticPolicy && pending ? stagger.Until(cell, pending->target) : 0.0);
        m_runtime.TickHairVisibility(false);
    }

    void CompanionSession::RequestState(bool sealed)
    {
        if (m_cleanup.Requested() || m_needsReconcile || m_runtime.IsLoading() ||
            !m_runtime.ActorLoaded() || !m_runtime.EquippedHelmetFitted()) {
            REX::WARN("[Companion {:08X}] request rejected: session not ready", ActorFormID());
            return;
        }
        m_runtime.RefreshHelmetPresentation();
        if (!m_runtime.VanillaSealed() || !m_runtime.CompanionPresentationAllowed()) return;
        if (!sealed && !m_runtime.CanHideHelmet()) {
            REX::WARN("[Companion {:08X}] removal rejected by the actor's native environment conditions", ActorFormID());
            return;
        }
        const auto status = m_protocol.GetStatus();
        if (const auto blocker = m_runtime.TransitionBlocker(status.OwnedSceneHandle())) {
            REX::WARN("[Companion {:08X}] request rejected: actor busy ({})", ActorFormID(), EnumName(*blocker, kInterruptReasonNames));
            return;
        }
        m_protocol.Submit(Request{ .target = TargetFor(sealed), .kind = RequestKind::Manual });
    }

    void CompanionSession::ArmCockpitArrival(std::uint32_t source, double nowSeconds)
    {
        m_cockpitArrival.Arm(source, m_cell, m_automatic && m_adopted && !m_cleanup.Requested(), nowSeconds);
    }

    void CompanionSession::EquipmentChanged()
    {
        m_runtime.InvalidateEquippedHelmet();
        m_needsReconcile = true;
        if (!m_runtime.ActorLoaded()) return;
        m_protocol.Interrupt(InterruptReason::EquipmentChanged);
        m_runtime.DestroyProxy();
    }

    void CompanionSession::OnSceneEvent(const OSF::API::OSFSceneEvent& event)
    {
        if (m_cleanup.Requested() || m_needsReconcile || !m_runtime.HandleHelmetSceneEvent(event, m_needsReconcile)) return;
        if (event.eventType == OSF::API::SceneEventType::kCue) m_protocol.OnCue(event.sceneHandle, event.cue ? event.cue : "");
        else if (event.eventType == OSF::API::SceneEventType::kSceneEnd) m_protocol.OnSceneEnd(event.sceneHandle, event.result == 0);
    }

    void CompanionSession::ApplySettings(const LiveSettings& settings)
    {
        if (m_automatic && settings.mode != m_runtime.Mode()) {
            m_needsReconcile = true;
            if (settings.mode == BehaviorMode::Manual) m_adopted = false;
            m_manualFollow.Reset();
        }
        if (!settings.companionEnabled || settings.mode != BehaviorMode::Automatic) m_cockpitArrival.Reset();
        m_runtime.ApplySettings(settings);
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
        const bool loaded = m_runtime.ActorLoaded();
        const auto* actor = loaded ? m_runtime.GetActor() : nullptr;
        REX::INFO("[Companion {:08X}] phase={} desired={} scene={} hold={} loaded={} fitted={} reconcile={} releasing={} automatic={} cell={:08X} fallbacks={} holdingHelmet={} dialogueHeld={}",
            ActorFormID(), static_cast<int>(status.phase), static_cast<int>(status.desired), status.sceneHandle,
            status.helmetHoldSceneHandle, loaded, loaded && m_runtime.EquippedHelmetFitted(), m_needsReconcile, m_cleanup.Requested(), m_automatic,
            actor && actor->parentCell ? actor->parentCell->formID : 0, status.automaticFallbacks, status.holdingHelmet, status.dialogueHeld);
        if (loaded) m_runtime.LogHelmetDiagnostics();
    }
}
