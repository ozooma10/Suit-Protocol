#include "Integration/CompanionSession.h"
#include "Integration/ActorFrame.h"
#include "Integration/AirlockAccess.h"
#include "Integration/PresentationPersistence.h"
#include "Core/DiagnosticNames.h"
#include "Profiling/Profile.h"

namespace SuitProtocol
{
    CompanionSession::CompanionSession(const LiveSettings& settings, HelmetVariation& variation, RE::Actor* actor, bool automatic) :
        m_runtime(settings, variation, actor), m_protocol(m_runtime), m_automatic(automatic)
    {}

    bool CompanionSession::Initialize(bool restoring)
    {
        if (!m_runtime.Initialize()) return false;
        // Restore already-owned values even if equipment changed in the save.
        if (!restoring && (!m_runtime.ActorLoaded() || !m_runtime.EquippedHelmetCarriable())) return false;
        if (!PresentationPersistence::BindCompanion(ActorFormID(), m_automatic)) return false;
        REX::INFO("[Companion {:08X}] {} {} session", ActorFormID(), restoring ? "restored" : "bound",
            m_automatic ? "automatic follower" : "explicit manual");
        return true;
    }

    void CompanionSession::Tick(double nowSeconds, const FrameUIState& ui, bool loading, bool animationAvailable,
        const CompanionStagger& stagger, std::size_t proximityRank, bool airlockSealing, bool loadDoorSealing,
        FollowerState follower, const Status& player, std::optional<Request> manualCommand,
        const PlayerSuitContext& playerSuit, bool playerExposedExterior, std::optional<TargetState> playerOverride,
        const PresentationActorValues* actorValues)
    {
        if (m_released) return;
        SP_PROFILE_SCOPE("Companion.SessionTick");
        ActorFrame frame{ m_runtime, m_protocol, m_activity, nowSeconds, ui, loading, animationAvailable };
        if (loading || !m_runtime.ActorLoaded()) {
            m_manualFollow.Reset();
            m_place.MarkFaded();
            m_staleAirlock.Reset();
            if (!m_unavailable) {
                m_loggedBusy = BusyReason::None;
                m_protocol.Tick(Context{ .loading = true });
                m_runtime.ResetHeadlamp();
                m_runtime.ResetHairVisibilityForLoad();
                m_autoPolicy.Reset();
                m_activity.Reset();
                if (!m_adopted) m_needsReconcile = true;
            }
            m_unavailable = true;
            return;
        }
        if (m_unavailable) m_runtime.InvalidateEquippedHelmet();
        m_unavailable = false;

        const auto [place, cellChanged, areaChanged] = m_place.Observe(m_runtime.ReadPlace(&m_place.Current()), ui.fading);

        std::optional<bool> hasAirlockInteriorCache;
        const auto readAirlockInterior = [&]() {
            if (!hasAirlockInteriorCache) {
                hasAirlockInteriorCache = m_runtime.HasAirlockInteriorKeyword();
            }
            return *hasAirlockInteriorCache;
        };
        const auto& playerPlace = playerSuit.place;
        const auto currentStatus = m_protocol.GetStatus();
        const bool staleClearFinished = m_staleAirlock.ClearedInFlight() &&
            m_staleAirlock.NeedsFreshConditions(readAirlockInterior());
        m_runtime.RefreshHelmetPresentation(nowSeconds, m_needsReconcile || areaChanged || cellChanged ||
            HelmetPolicyCadence::NeedsFreshPolicy(currentStatus) || m_cleanup.Requested() || manualCommand ||
            staleClearFinished, &currentStatus, &playerSuit, &place, actorValues);
        if (!m_runtime.VanillaSealed()) return;

        auto* actor = frame.Actor();
        const bool carriable = m_runtime.EquippedHelmetCarriable();
        if ((actor->IsDead() || !carriable) && !m_cleanup.Requested())
            RequestRelease(CompanionReleaseReason::PresentationConflict);
        if (!m_runtime.CompanionPresentationAllowed() && !m_cleanup.Requested()) {
            if (m_runtime.ExternalSuitOverrideChanged()) {
                REX::WARN("[Companion {:08X}] releasing: spacesuit visibility externally changed", ActorFormID());
                RequestRelease(CompanionReleaseReason::PresentationConflict);
            } else {
                REX::INFO("[Companion {:08X}] releasing: spacesuit hidden by native or mod policy", ActorFormID());
                RequestRelease(CompanionReleaseReason::SuitHidden);
            }
        }
        if (m_cleanup.Requested()) {
            m_runtime.BeginPresentationRelease();
            m_protocol.Reconcile(TargetFor(*m_runtime.VanillaSealed()));
            if (m_runtime.ReleasePresentation()) {
                m_released = PresentationPersistence::ClearCompanion(ActorFormID(), m_runtime.PresentationEpoch());
                if (m_released) REX::INFO("[Companion {:08X}] released; vanilla presentation restored", ActorFormID());
            }
            return;
        }

        const bool automaticPolicy = m_automatic && m_runtime.Mode() == BehaviorMode::Automatic;
        bool breathable = m_runtime.CanHideHelmet();
        const bool staleAirlockContext = m_automatic && follower == FollowerState::Following &&
            playerExposedExterior && SameExteriorWalk(playerPlace, place) && breathable;
        if (m_staleAirlock.ClearedInFlight() || staleAirlockContext) {
            const bool hasAirlockInterior = readAirlockInterior();
            const bool staleAirlockEligible = staleAirlockContext && hasAirlockInterior;
            if (const auto stale = m_staleAirlock.Evaluate(nowSeconds, staleAirlockEligible, hasAirlockInterior, [&] {
                    auto* playerActor = RE::PlayerCharacter::GetSingleton();
                    return playerActor && actor && AirlockAccess::IsStaleAirlockInteriorCompanion(*playerActor, *actor);
                }); stale.overrideExposed) {
                breathable = false;
                if (stale.dispatchClear && actor) {
                    const bool dispatched = AirlockAccess::ClearStaleInsideAirlock(*actor);
                    REX::INFO("[Airlock {:08X}] {} stale inside-airlock state in exposed exterior",
                        ActorFormID(), dispatched ? "cleared" : "detected (quest dispatch unavailable)");
                }
            }
        } else {
            m_staleAirlock.Reset();
        }

        if (m_needsReconcile) {
            m_runtime.ResetHeadlamp();
            auto baseline = TargetFor(*m_runtime.VanillaSealed());
            if (m_automatic) {
                baseline = m_adopted ? m_protocol.GetStatus().stable :
                    (automaticPolicy ? TargetFor(!breathable) : player.stable);
            }
            m_protocol.Reconcile(baseline);
            m_autoPolicy.Reset();
            m_manualFollow.Reset();
            m_needsReconcile = false;
            m_adopted = true;
            m_place.Set(place);
        } else {
            m_place.Commit(place);
        }

        auto status = m_protocol.GetStatus();
        const bool anticipatedSeal = airlockSealing || loadDoorSealing;
        std::optional<InterruptReason> blocker;
        bool blockerSampled = false;
        const auto ensureBlocker = [&]() -> std::optional<InterruptReason> {
            if (!blockerSampled) {
                blocker = frame.CheckAvailability(status, loadDoorSealing);
                blockerSampled = true;
            }
            return blocker;
        };
        if (loading || status.active || status.pending || status.helmetHoldSceneHandle ||
            status.photoModeHeld || status.dialogueHeld || anticipatedSeal ||
            manualCommand.has_value() || m_manualFollow.Pending()) {
            (void)ensureBlocker();
        }
        if (m_automatic) frame.ObserveActivity(automaticPolicy);

        BusyReason loggedBusy{ BusyReason::None };
        if (!ui.pauseFrozen && (automaticPolicy || !breathable)) {
            const auto mirroredOverride = SamePlace(playerPlace, m_place.Current()) ? playerOverride : std::nullopt;
            const auto natural = AutoPolicy::NaturalTarget(breathable, anticipatedSeal);
            const auto desired = (!breathable || anticipatedSeal) ? natural : mirroredOverride.value_or(natural);
            const double startNotBefore = stagger.Until(frame.Cell(), desired, ActorFormID());
            if (!breathable || (anticipatedSeal && !ensureBlocker() && m_runtime.ReadBodyBusy() == BusyReason::None &&
                nowSeconds >= startNotBefore)) {
                m_manualFollow.Reset();
                m_protocol.AbortUnseal();
                status = m_protocol.GetStatus();
            }
            const bool wantsChange = desired != status.stable && !status.active;
            const auto busy = wantsChange ? frame.ReadBusy(ensureBlocker(), !IsSealed(desired)) : BusyReason::None;
            const auto action = m_autoPolicy.Update({
                .now = nowSeconds,
                .breathable = breathable,
                .airlockSealing = anticipatedSeal,
                .busy = busy != BusyReason::None,
                .areaChanged = areaChanged,
                .carriable = carriable,
                .animationAvailable = animationAvailable,
                .current = status.stable,
                .animating = status.active.has_value(),
                .startNotBefore = startNotBefore,
                .mirroredOverride = mirroredOverride,
                .mode = automaticPolicy ? BehaviorMode::Automatic : BehaviorMode::Manual
            });
            if (action != AutoAction::None) {
                const bool sealing = action == AutoAction::AnimateSeal || action == AutoAction::SnapSeal;
                REX::INFO("[Companion {:08X}] automatic -> {}", ActorFormID(), sealing ? "SEALED" : "UNSEALED");
                frame.ApplyAutoAction(action);
            } else if (desired != status.stable && !status.active && busy != BusyReason::None) {
                loggedBusy = busy;
                if (busy != m_loggedBusy) {
                    REX::DEBUG("[Companion {:08X}] waiting to go {}: {}", ActorFormID(),
                        EnumName(desired, kTargetNames), EnumName(busy, kBusyNames));
                }
            }
        } else if (!ui.pauseFrozen) {
            // A safe observation ends this exposure's timeout even for actors
            // whose ordinary helmet movement is controlled manually.
            m_autoPolicy.Reset();
        }
        if (!ui.pauseFrozen && breathable && !automaticPolicy && m_automatic && follower == FollowerState::Following) {
            if (manualCommand) m_manualFollow.Queue(*manualCommand);
            if (auto request = m_manualFollow.TakeReady(nowSeconds, player, status, proximityRank, ActorFormID())) {
                m_protocol.Submit(*request);
                status = m_protocol.GetStatus();
            }
            if (status.pending && !status.active && blocker) {
                loggedBusy = BusyFromInterrupt(*blocker);
                if (loggedBusy != BusyReason::None && loggedBusy != m_loggedBusy) {
                    REX::DEBUG("[Companion {:08X}] waiting to go {}: {}", ActorFormID(),
                        EnumName(status.pending->target, kTargetNames), EnumName(loggedBusy, kBusyNames));
                }
            }
        }
        m_loggedBusy = loggedBusy;
        m_runtime.MaintainHelmetPresentation();
        m_runtime.TickProxyMaintenance(false);
        frame.TickProtocol(blocker);
        if (!m_protocol.GetStatus().photoModeHeld) {
            m_runtime.TickHairVisibility(false);
            m_runtime.TickHeadlamp(nowSeconds, false);
        }
    }

    void CompanionSession::TickPaused(double nowSeconds, const FrameUIState& ui, bool animationAvailable)
    {
        if (m_released) return;
        auto status = m_protocol.GetStatus();
        if (!status.active && !status.pending && !status.helmetHoldSceneHandle &&
            !status.photoModeHeld && !status.dialogueHeld) {
            return;
        }
        SP_PROFILE_SCOPE("Companion.PausedTick");
        ActorFrame frame{ m_runtime, m_protocol, m_activity, nowSeconds, ui, !m_runtime.ActorLoaded(), animationAvailable };
        const auto blocker = frame.CheckAvailability(status, false);
        frame.TickProtocol(blocker);
    }

    void CompanionSession::RequestState(bool sealed)
    {
        if (m_cleanup.Requested() || m_needsReconcile || m_runtime.IsLoading() ||
            !m_runtime.ActorLoaded() || !m_runtime.EquippedHelmetCarriable()) {
            REX::WARN("[Companion {:08X}] request rejected: session not ready", ActorFormID());
            return;
        }
        m_runtime.RefreshHelmetPresentation();
        if (!m_runtime.VanillaSealed() || !m_runtime.CompanionPresentationAllowed()) return;
        if (!sealed && !m_runtime.CanHideHelmet()) {
            REX::INFO("[Companion {:08X}] removal rejected by the actor's native environment conditions", ActorFormID());
            return;
        }
        const auto status = m_protocol.GetStatus();
        if (const auto blocker = m_runtime.TransitionBlocker(status.OwnedSceneHandle())) {
            REX::WARN("[Companion {:08X}] request rejected: actor busy ({})", ActorFormID(), EnumName(*blocker, kInterruptReasonNames));
            return;
        }
        m_protocol.Submit(Request{ .target = TargetFor(sealed), .kind = RequestKind::Manual });
    }

    void CompanionSession::EquipmentChanged()
    {
        m_runtime.ResetHeadlamp();
        m_runtime.InvalidateEquippedHelmet();
        m_needsReconcile = true;
        if (!m_runtime.ActorLoaded()) return;
        m_protocol.Interrupt(InterruptReason::EquipmentChanged);
        m_runtime.DestroyProxy();
    }

    bool CompanionSession::OnSceneEvent(const OSF::API::OSFSceneEvent& event)
    {
        SP_PROFILE_SCOPE("Companion.SceneEvent");
        if (m_cleanup.Requested() || m_needsReconcile || !m_runtime.HandleHelmetSceneEvent(event, m_needsReconcile)) return false;
        if (event.eventType == OSF::API::SceneEventType::kCue) m_protocol.OnCue(event.sceneHandle, event.cue ? event.cue : "");
        else if (event.eventType == OSF::API::SceneEventType::kNodeTransition) m_protocol.OnNodeTransition(event.sceneHandle);
        else if (event.eventType == OSF::API::SceneEventType::kSceneEnd) m_protocol.OnSceneEnd(event.sceneHandle, event.result == 0);
        return true;
    }

    void CompanionSession::ApplySettings(const LiveSettings& settings)
    {
        if (m_automatic && settings.mode != m_runtime.Mode()) {
            m_autoPolicy.Reset();
            m_manualFollow.Reset();
            if (settings.mode == BehaviorMode::Manual) m_activity.CancelPostCombatHold();
        }
        m_runtime.ApplySettings(settings);
    }

    void CompanionSession::DiscardRetiredWorld(DetachedActorVisuals* outVisuals)
    {
        m_autoPolicy.Reset();
        m_staleAirlock.Reset();
        m_protocol.ResetForLoad();
        m_runtime.DiscardRetiredWorld(outVisuals);
    }

    void CompanionSession::Dump() const
    {
        const auto status = m_protocol.GetStatus();
        const bool loaded = m_runtime.ActorLoaded();
        const auto* actor = loaded ? m_runtime.GetActor() : nullptr;
        REX::INFO("[Companion {:08X}] phase={} desired={} scene={} hold={} loaded={} fitted={} reconcile={} releasing={} automatic={} cell={:08X} holdingHelmet={} dialogueHeld={} photoModeHeld={}",
            ActorFormID(), static_cast<int>(status.phase), static_cast<int>(status.desired), status.sceneHandle,
            status.helmetHoldSceneHandle, loaded, loaded && m_runtime.EquippedHelmetFitted(), m_needsReconcile, m_cleanup.Requested(), m_automatic,
            actor && actor->parentCell ? actor->parentCell->formID : 0, status.holdingHelmet, status.dialogueHeld, status.photoModeHeld);
        if (loaded) m_runtime.LogHelmetDiagnostics();
    }
}
