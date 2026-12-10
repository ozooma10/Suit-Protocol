#include "Core/Protocol.h"

#include <cmath>
#include <utility>

namespace SuitProtocol
{
    std::int32_t Protocol::StartScene(const Request* transition)
    {
        // OSF can emit lifecycle cues synchronously, before StartScene returns
        // the handle that identifies them. OnCue/OnSceneEnd defer those.
        m_deferredSceneEvents.clear();
        m_sceneStartInProgress = true;
        std::int32_t handle{};
        try {
            handle = transition ? m_runtime.StartTransition(*transition) : m_runtime.StartHelmetHold();
        } catch (...) {
            // Treat a failed runtime call like a rejected start, including any
            // cues it already emitted. Start() applies the existing fallback.
        }
        m_sceneStartInProgress = false;
        if (!handle) m_deferredSceneEvents.clear();
        return handle;
    }

    void Protocol::ReplayDeferredSceneEvents(std::int32_t sceneHandle)
    {
        for (const auto& event : std::exchange(m_deferredSceneEvents, {})) {
            if (event.sceneHandle != sceneHandle) continue;
            if (event.sceneEnd) OnSceneEnd(event.sceneHandle, event.runtimeSucceeded);
            else if (event.nodeTransition) OnNodeTransition(event.sceneHandle);
            else OnCue(event.sceneHandle, event.cue);
        }
    }

    bool Protocol::ToggleHelmetHold()
    {
        if (m_runtime.HelmetPresentationExcluded()) return false;
        if (m_helmetHoldSceneHandle) {
            if (m_helmetHoldReleasing) return true;
            if (m_helmetHoldEntered && m_pausedSceneHandle != m_helmetHoldSceneHandle) {
                m_helmetHoldReleasing = true;
                if (m_runtime.AdvanceHelmetHold(m_helmetHoldSceneHandle)) return true;
                m_helmetHoldReleasing = false;
            } else if (!m_helmetHoldEntered && m_helmetHoldCarrier == HelmetCarrier::Hand &&
                       m_pausedSceneHandle != m_helmetHoldSceneHandle) {
                const RedirectPlan plan{
                    .kind = RedirectKind::LowerToStow,
                    .request = Request{ .target = TargetState::Unsealed, .kind = RequestKind::Manual }
                };
                if (m_runtime.RedirectTransition(m_helmetHoldSceneHandle, plan)) {
                    m_helmetHoldReleasing = true;
                    m_helmetHoldRedirectInFlight = true;
                    return true;
                }
            }
            m_runtime.StopTransitionAudio();
            EndHelmetHold(true);
            return true;
        }
        if (m_active || m_pending || m_stable != TargetState::Unsealed || m_desired != TargetState::Unsealed ||
            m_runtime.VisualSealed()) {
            m_runtime.Notify("UNSEAL HELMET FIRST");
            return false;
        }

        m_helmetHoldCarrier = HelmetCarrier::Hip;
        m_helmetHoldEntered = false;
        m_helmetHoldReleasing = false;
        m_helmetHoldRedirectInFlight = false;
        const auto handle = StartScene(nullptr);
        if (!handle) {
            m_runtime.Notify("HELMET HOLD UNAVAILABLE");
            return false;
        }
        m_helmetHoldSceneHandle = handle;
        ReplayDeferredSceneEvents(handle);
        return true;
    }

    bool Protocol::PromoteHelmetHoldToSeal(Request request, bool urgent)
    {
        if (!m_helmetHoldSceneHandle || request.instant) return false;
        const auto handle = m_helmetHoldSceneHandle;
        std::optional<RedirectKind> kind;
        HelmetCarrier carrier = m_helmetHoldCarrier;
        if (m_helmetHoldCarrier == HelmetCarrier::Hand) {
            kind = RedirectKind::RaiseFromHand;
            request.fromHelmetHold = true;
        } else if (m_helmetHoldCarrier == HelmetCarrier::Hip && m_helmetHoldReleasing) {
            kind = RedirectKind::QuickPickupFromHip;
            request.fromHelmetHold = false;
        }
        if (!kind) return false;

        ForgetPausedScene(handle);
        if (!m_runtime.RedirectTransition(handle, { .kind = *kind, .request = request, .urgent = urgent })) return false;

        m_helmetHoldSceneHandle = 0;
        m_helmetHoldCarrier = HelmetCarrier::Hip;
        m_helmetHoldEntered = false;
        m_helmetHoldReleasing = false;
        m_helmetHoldRedirectInFlight = false;
        m_pending.reset();
        m_desired = TargetState::Sealed;
        m_phase = Phase::Sealing;
        m_active = Transition{
            .request = std::move(request),
            .snapshot = { .stable = m_stable, .visualSealed = m_runtime.VisualSealed() },
            .sceneHandle = handle,
            .carrier = carrier,
            .redirectInFlight = true
        };
        return true;
    }

    bool Protocol::TryRedirectActive(RedirectKind kind, Request request, bool urgent)
    {
        if (!m_active) return false;
        const auto handle = m_active->sceneHandle;
        ForgetPausedScene(handle);
        if (kind == RedirectKind::LowerToStow) {
            m_runtime.SetHairFade(1.0F, kHairFadeInSeconds);
        }
        if (m_active->autoAdvanceSuppressed) {
            (void)m_runtime.SetSceneAutoAdvance(handle, true);
            m_active->autoAdvanceSuppressed = false;
        }
        if (!m_runtime.RedirectTransition(handle, { .kind = kind, .request = request, .urgent = urgent })) return false;

        m_active->dwellAdvancing = false;
        m_active->dwell.Reset();
        m_pending.reset();
        switch (kind) {
        case RedirectKind::LowerToStow:
            m_stable = TargetState::Unsealed;
            m_desired = TargetState::Unsealed;
            m_phase = Phase::Unsealing;
            m_active->snapshot = { .stable = TargetState::Unsealed, .visualSealed = false };
            m_active->request = std::move(request);
            m_active->carrier = HelmetCarrier::Hand;
            m_active->committed = true;
            m_active->detachedFromHead = true;
            m_active->holdingHelmet = false;
            m_active->commitLocked = false;
            m_active->redirectInFlight = true;
            m_active->bufferedReverse.reset();
            break;
        case RedirectKind::FastRemoveFromHead:
            m_stable = TargetState::Sealed;
            m_desired = TargetState::Unsealed;
            m_phase = Phase::Unsealing;
            m_active->snapshot = { .stable = TargetState::Sealed, .visualSealed = true };
            m_active->request = std::move(request);
            m_active->carrier = HelmetCarrier::Head;
            m_active->committed = false;
            m_active->detachedFromHead = false;
            m_active->holdingHelmet = false;
            m_active->commitLocked = false;
            m_active->redirectInFlight = true;
            m_active->bufferedReverse.reset();
            m_runtime.OnUnsealStarted();
            break;
        case RedirectKind::RaiseFromHand:
            m_stable = TargetState::Unsealed;
            m_desired = TargetState::Sealed;
            m_phase = Phase::Sealing;
            m_active->snapshot = { .stable = TargetState::Unsealed, .visualSealed = false };
            m_active->request = std::move(request);
            m_active->carrier = HelmetCarrier::Hand;
            m_active->committed = false;
            m_active->detachedFromHead = false;
            m_active->holdingHelmet = false;
            m_active->commitLocked = false;
            m_active->redirectInFlight = true;
            m_active->bufferedReverse.reset();
            break;
        case RedirectKind::QuickPickupFromHip:
            m_stable = TargetState::Unsealed;
            m_desired = TargetState::Sealed;
            m_phase = Phase::Sealing;
            m_active->snapshot = { .stable = TargetState::Unsealed, .visualSealed = false };
            m_active->request = std::move(request);
            m_active->carrier = HelmetCarrier::Hip;
            m_active->committed = false;
            m_active->detachedFromHead = false;
            m_active->holdingHelmet = false;
            m_active->commitLocked = false;
            m_active->redirectInFlight = true;
            m_active->bufferedReverse.reset();
            break;
        }
        return true;
    }

    void Protocol::FlushBufferedReverse()
    {
        if (!m_active || m_active->commitLocked || m_active->redirectInFlight || !m_active->bufferedReverse) return;
        auto next = *std::exchange(m_active->bufferedReverse, std::nullopt);
        if (next.target != m_active->request.target) Submit(std::move(next));
    }

    void Protocol::Submit(Request request)
    {
        if (m_runtime.HelmetPresentationExcluded()) return;

        if (request.target == TargetState::Sealed && m_helmetHoldSceneHandle) {
            if (!request.instant && PromoteHelmetHoldToSeal(request, false)) return;
            request.fromHelmetHold = m_helmetHoldEntered;
            EndHelmetHold(!request.fromHelmetHold);
        }

        if (!m_active) {
            if (request.target == m_stable) {
                if (m_pending && m_pending->fromHelmetHold) m_runtime.SetStowedHelmetVisible(true);
                m_desired = request.target;
                m_pending.reset();
            } else {
                if (m_pending) {
                    request.fromHelmetHold |= m_pending->fromHelmetHold;
                    if (m_pending->kind == RequestKind::Manual) request.kind = RequestKind::Manual;
                }
                m_desired = request.target;
                m_pending = std::move(request);
            }
            return;
        }

        if (request.target == m_active->request.target) {
            if (m_active->bufferedReverse) {
                m_active->bufferedReverse.reset();
                if (m_active->commitLocked && m_pausedSceneHandle != m_active->sceneHandle) {
                    m_runtime.SetSceneSpeed(m_active->sceneHandle, m_active->preBoostSpeed);
                }
            }
            if (request.kind == RequestKind::Manual) m_active->request.kind = RequestKind::Manual;
            m_desired = request.target;
            return;
        }

        if (request.instant) {
            Snap(request.target);
            return;
        }

        // A second manual press countermands the motion in progress without teleporting
        // the helmet: keep the live hand prop and redirect in-session whenever possible,
        // micro-buffering across the brief seating overlap and coalescing rapid taps.
        if (request.kind == RequestKind::Manual) {
            if (m_active->commitLocked) {
                if (!m_active->bufferedReverse && m_pausedSceneHandle != m_active->sceneHandle) {
                    const auto currentSpeed = m_runtime.SceneSpeed(m_active->sceneHandle);
                    m_active->preBoostSpeed = (std::isfinite(currentSpeed) && currentSpeed > 0.0F) ? currentSpeed : 1.0F;
                }
                m_active->bufferedReverse = std::move(request);
                m_desired = m_active->bufferedReverse->target;
                if (m_pausedSceneHandle != m_active->sceneHandle) {
                    m_runtime.SetSceneSpeed(m_active->sceneHandle, 1.25F);
                }
                return;
            }
            if (m_active->redirectInFlight) {
                m_active->bufferedReverse = std::move(request);
                m_desired = m_active->bufferedReverse->target;
                return;
            }

            if (request.target == TargetState::Unsealed) {
                if (m_active->carrier == HelmetCarrier::Hand &&
                    TryRedirectActive(RedirectKind::LowerToStow, request, false)) {
                    return;
                }
                if (m_active->carrier == HelmetCarrier::Head &&
                    TryRedirectActive(RedirectKind::FastRemoveFromHead, request, false)) {
                    return;
                }
            } else {
                if (m_active->carrier == HelmetCarrier::Hand &&
                    TryRedirectActive(RedirectKind::RaiseFromHand, request, false)) {
                    return;
                }
                if (m_active->carrier == HelmetCarrier::Hip &&
                    TryRedirectActive(RedirectKind::QuickPickupFromHip, request, false)) {
                    return;
                }
            }

            // Clean pre-pickup/pre-unseal cancel (helmet never left Hip/Head), or fallback
            // when seamless in-session redirection is unavailable.
            m_runtime.StopTransitionAudio();
            request.fromHelmetHold = request.target == TargetState::Sealed && m_active->holdingHelmet;
            m_pending.reset();
            Abort(false, request.fromHelmetHold);
            if (request.target == m_stable) m_desired = m_stable;
            else {
                m_desired = request.target;
                m_pending = std::move(request);
            }
            return;
        }
    }

    void Protocol::Snap(TargetState target)
    {
        if (m_runtime.HelmetPresentationExcluded()) return;
        const bool wasAlreadyUnsealing = m_active && !IsSealed(m_active->request.target);
        const bool wasUncommittedUnseal = wasAlreadyUnsealing && !m_active->committed;
        const bool wasSealed = m_stable == TargetState::Sealed;
        AbandonAll(IsSealed(target) && wasUncommittedUnseal);
        if (!IsSealed(target) && wasSealed && !wasAlreadyUnsealing) {
            m_runtime.OnUnsealStarted();
        }
        Finish(target);
    }

    void Protocol::AbortUnseal()
    {
        if (m_runtime.HelmetPresentationExcluded()) return;
        if (m_helmetHoldSceneHandle) {
            if (m_helmetHoldCarrier == HelmetCarrier::Hand &&
                PromoteHelmetHoldToSeal(Request{ .target = TargetState::Sealed, .kind = RequestKind::Automatic }, true)) {
                return;
            }
            m_runtime.StopTransitionAudio();
            EndHelmetHold(true);
        }
        if (m_pending && m_pending->target == TargetState::Unsealed) {
            m_pending.reset();
            m_desired = m_stable;
        }
        if (m_active && m_active->request.target == TargetState::Unsealed) {
            if (m_active->carrier == HelmetCarrier::Hand && !m_active->redirectInFlight &&
                TryRedirectActive(RedirectKind::RaiseFromHand,
                    Request{ .target = TargetState::Sealed, .kind = RequestKind::Automatic }, true)) {
                return;
            }
            m_runtime.StopTransitionAudio();
            Abort(false);
        }
    }

    void Protocol::AbandonAll(bool notifyHeadlampRollback)
    {
        m_runtime.SetHairFade(1.0F, kHairFadeInSeconds);
        m_runtime.StopTransitionAudio();
        EndHelmetHold(false);
        Abort(false, false, notifyHeadlampRollback);
        m_pending.reset();
    }

    void Protocol::Tick(const Context& context)
    {
        if (!context.loading && m_runtime.HelmetPresentationExcluded()) {
            if (m_active || m_pending || m_helmetHoldSceneHandle || m_phase == Phase::Reconciling ||
                IsSealed(m_stable) != m_runtime.VisualSealed()) Reconcile();
            return;
        }

        if (context.loading) {
            m_runtime.SetHairFade(1.0F, 0.0F);
            m_runtime.StopTransitionAudio();
            EndHelmetHold(false);
            m_pending.reset();
            if (m_active) Interrupt(InterruptReason::Loading, false);
            m_desired = m_stable;
            m_runtime.SetStowedHelmetVisible(false);
            m_phase = Phase::Reconciling;
            return;
        }

        if (m_phase == Phase::Reconciling) {
            m_phase = StablePhase(m_stable);
            m_runtime.SetStowedHelmetVisible(!IsSealed(m_stable) && !m_helmetHoldEntered);
        }

        if (m_helmetHoldSceneHandle && m_helmetHoldRedirectInFlight &&
            !m_runtime.RedirectPending(m_helmetHoldSceneHandle)) {
            m_helmetHoldRedirectInFlight = false;
        }
        if (m_active && m_active->redirectInFlight && !m_runtime.RedirectPending(m_active->sceneHandle)) {
            m_active->redirectInFlight = false;
            FlushBufferedReverse();
        }

        if (m_dialoguePaused && !context.dialogue) m_dialoguePaused = false;
        if (m_photoModePaused && !context.photoMode) m_photoModePaused = false;
        if (m_pausedSceneHandle && !m_dialoguePaused && !m_photoModePaused) {
            const auto handle = std::exchange(m_pausedSceneHandle, 0);
            // Restore only a pause we still own; settle if the scene was changed externally.
            const auto speed = m_runtime.SceneSpeed(handle);
            if (!context.playerStable || !context.animationAvailable || !std::isfinite(speed) || speed < 0.0F ||
                (speed == 0.0F && !m_runtime.SetSceneSpeed(handle, m_pausedResumeSpeed))) {
                Interrupt(InterruptReason::ExternalScene);
            }
        }

        // Context-aware post-unseal carry dwell (never drives the explicit Carry hotkey).
        if (m_active && m_active->committed && m_active->holdingHelmet &&
            m_active->request.target == TargetState::Unsealed &&
            !m_active->redirectInFlight && !m_active->dwellAdvancing &&
            m_pausedSceneHandle != m_active->sceneHandle) {
            switch (m_active->dwell.Update(context.dtSeconds, context.carryDwell)) {
            case CarryDwellAction::Extend:
                if (m_runtime.SetSceneAutoAdvance(m_active->sceneHandle, false)) {
                    m_active->autoAdvanceSuppressed = true;
                }
                break;
            case CarryDwellAction::StowNow:
                m_active->dwellAdvancing = true;
                if (m_active->autoAdvanceSuppressed) {
                    (void)m_runtime.SetSceneAutoAdvance(m_active->sceneHandle, true);
                    m_active->autoAdvanceSuppressed = false;
                }
                (void)m_runtime.AdvanceUnsealHold(m_active->sceneHandle);
                break;
            case CarryDwellAction::None:
            case CarryDwellAction::Hold:
                break;
            }
        }

        if (m_active || !m_pending) return;
        const Request request = *m_pending;
        if (request.target == m_stable) {
            m_pending.reset();
            m_desired = m_stable;
            return;
        }

        if (!request.instant) {
            if (!context.playerStable) return;
            // After a countermand stops an owned scene, OSF may still reserve
            // the actor until it processes the stop.
            if (context.animationAvailable && m_runtime.CurrentActorScene()) return;
        }

        m_pending.reset();
        Start(request, context);
    }

    void Protocol::Start(const Request& request, const Context& context)
    {
        const bool sealing = request.target == TargetState::Sealed;
        if (request.instant) {
            if (!sealing && m_stable == TargetState::Sealed) m_runtime.OnUnsealStarted();
            Finish(request.target);
            return;
        }

        if (!context.animationAvailable) {
            if (request.kind == RequestKind::Automatic) {
                if (!sealing && m_stable == TargetState::Sealed) m_runtime.OnUnsealStarted();
                Finish(request.target);
            } else {
                m_desired = m_stable;
                if (request.fromHelmetHold) m_runtime.SetStowedHelmetVisible(true);
                m_runtime.Notify("HELMET ANIMATION UNAVAILABLE");
            }
            return;
        }

        const Snapshot snapshot{ .stable = m_stable, .visualSealed = m_runtime.VisualSealed() };
        const auto handle = StartScene(&request);
        if (!handle) {
            if (sealing || request.kind == RequestKind::Automatic) {
                if (!sealing && m_stable == TargetState::Sealed) m_runtime.OnUnsealStarted();
                Finish(request.target);
            } else {
                Restore(snapshot);
                m_runtime.Notify("HELMET ANIMATION FAILED");
            }
            return;
        }

        const auto initialCarrier = sealing
            ? (request.fromHelmetHold ? HelmetCarrier::Hand : HelmetCarrier::Hip)
            : HelmetCarrier::Head;
        m_phase = sealing ? Phase::Sealing : Phase::Unsealing;
        m_active = Transition{ .request = request, .snapshot = snapshot, .sceneHandle = handle, .carrier = initialCarrier };
        if (!sealing) m_runtime.OnUnsealStarted();
        ReplayDeferredSceneEvents(handle);
    }

    void Protocol::OnNodeTransition(std::int32_t sceneHandle)
    {
        if (m_runtime.HelmetPresentationExcluded()) return;
        if (m_sceneStartInProgress) {
            m_deferredSceneEvents.push_back({ .sceneHandle = sceneHandle, .nodeTransition = true });
            return;
        }
        if (m_helmetHoldSceneHandle && m_helmetHoldSceneHandle == sceneHandle) {
            m_helmetHoldRedirectInFlight = false;
            return;
        }
        if (!m_active || m_active->sceneHandle != sceneHandle) return;
        if (m_active->redirectInFlight) {
            m_active->redirectInFlight = false;
            FlushBufferedReverse();
        }
    }

    void Protocol::OnCue(std::int32_t sceneHandle, std::string_view cue)
    {
        if (m_runtime.HelmetPresentationExcluded()) return;
        if (m_sceneStartInProgress) {
            m_deferredSceneEvents.push_back({ .sceneHandle = sceneHandle, .cue = std::string(cue) });
            return;
        }
        const bool hold = m_helmetHoldSceneHandle && m_helmetHoldSceneHandle == sceneHandle;
        if (!hold && (!m_active || m_active->sceneHandle != sceneHandle)) return;
        // Ignore stale cues emitted by the outgoing node while an in-session ReplaceNode is preparing.
        if (hold ? m_helmetHoldRedirectInFlight : m_active->redirectInFlight) return;

        auto& holding = hold ? m_helmetHoldEntered : m_active->holdingHelmet;
        auto& carrier = hold ? m_helmetHoldCarrier : m_active->carrier;
        if (cue == "suitprotocol.hold.enter") {
            const bool wasHolding = holding;
            holding = true;
            carrier = HelmetCarrier::Hand;
            m_runtime.SetStowedHelmetVisible(false);
            if (!hold && !wasHolding && m_active && m_active->request.target == TargetState::Unsealed) {
                m_active->dwell.Begin();
                m_active->dwellAdvancing = false;
            }
        } else if (cue == "suitprotocol.hold.exit") {
            holding = false;
            if (!hold && m_active) {
                m_active->dwell.Reset();
                m_active->dwellAdvancing = false;
            }
        } else if (cue == "suitprotocol.stow.suspend") {
            carrier = HelmetCarrier::Hand;
            m_runtime.SetStowedHelmetVisible(false);
        } else if (cue == "suitprotocol.stow.resume") {
            holding = false;
            carrier = HelmetCarrier::Hip;
            m_runtime.SetStowedHelmetVisible(true);
        } else if (cue == "suitprotocol.stow.handoff") {
            holding = false;
            carrier = HelmetCarrier::Hip;
            m_runtime.BeginStowedHelmetHandoff();
        }
        if (m_dialoguePaused && m_pausedSceneHandle == sceneHandle && !holding) {
            Interrupt(InterruptReason::ExternalScene);
            return;
        }
        if (hold) return;

        if (cue == "suitprotocol.hair.fade_out") {
            if (IsSealed(m_active->request.target)) m_active->commitLocked = true;
            m_runtime.SetHairFade(0.0F, kHairFadeOutSeconds);
        } else if (cue == "suitprotocol.helmet.fade_out") {
            if (IsSealed(m_active->request.target)) m_active->commitLocked = true;
        } else if (cue == "suitprotocol.hair.fade_hidden") {
            m_runtime.SetHairFade(0.0F, 0.0F);
        } else if (cue == "suitprotocol.hair.fade_in") {
            m_runtime.SetHairFade(1.0F, kHairFadeInSeconds);
        } else if (cue == "suitprotocol.helmet.show_head") {
            m_active->carrier = HelmetCarrier::Head;
            m_runtime.SetVisualSealed(true);
        } else if (cue == "suitprotocol.helmet.hide_head") {
            m_active->carrier = HelmetCarrier::Hand;
            m_runtime.SetVisualSealed(false);
            if (!IsSealed(m_active->request.target) && !std::exchange(m_active->detachedFromHead, true)) {
                m_runtime.OnHelmetDetachedFromHead();
            }
        } else if (cue == "suitprotocol.transition.commit" && !m_active->committed) {
            m_active->committed = true;
            m_active->carrier = IsSealed(m_active->request.target) ? HelmetCarrier::Head : HelmetCarrier::Hand;
            m_runtime.SetVisualSealed(IsSealed(m_active->request.target));
            if (!IsSealed(m_active->request.target) && !std::exchange(m_active->detachedFromHead, true)) {
                m_runtime.OnHelmetDetachedFromHead();
            }
        } else if (cue == "suitprotocol.seat.settled") {
            m_active->commitLocked = false;
            if (IsSealed(m_active->request.target)) {
                m_runtime.OnSealSettled();
            }
            FlushBufferedReverse();
        }
    }

    void Protocol::Settle(TargetState stable, bool visualSealed, bool showStow)
    {
        m_runtime.SetHairFade(1.0F, kHairFadeInSeconds);
        m_runtime.SetVisualSealed(visualSealed);
        m_runtime.SetStowedHelmetVisible(showStow);
        m_stable = stable;
        m_desired = m_pending ? m_pending->target : stable;
        m_phase = StablePhase(stable);
    }

    void Protocol::Finish(TargetState target, bool restoreStow)
    {
        Settle(target, IsSealed(target), restoreStow && !IsSealed(target));
        if (IsSealed(target)) m_runtime.OnSealFinished();
    }

    void Protocol::Restore(const Snapshot& snapshot, bool notifyUnsealAborted)
    {
        Settle(snapshot.stable, snapshot.visualSealed, !IsSealed(snapshot.stable));
        if (notifyUnsealAborted && IsSealed(snapshot.stable)) {
            m_runtime.OnUnsealAbortedStayedSealed();
        }
    }

    void Protocol::OnSceneEnd(std::int32_t sceneHandle, bool runtimeSucceeded)
    {
        if (m_sceneStartInProgress) {
            m_deferredSceneEvents.push_back({ .sceneHandle = sceneHandle, .sceneEnd = true, .runtimeSucceeded = runtimeSucceeded });
            return;
        }
        ForgetPausedScene(sceneHandle);
        if (m_helmetHoldSceneHandle && m_helmetHoldSceneHandle == sceneHandle) {
            m_helmetHoldSceneHandle = 0;
            m_helmetHoldCarrier = HelmetCarrier::Hip;
            m_helmetHoldEntered = false;
            m_helmetHoldReleasing = false;
            m_helmetHoldRedirectInFlight = false;
            if (m_stable == TargetState::Unsealed && m_desired == TargetState::Unsealed) m_runtime.SetStowedHelmetVisible(true);
            return;
        }
        if (!m_active || m_active->sceneHandle != sceneHandle) return;

        auto finished = *std::exchange(m_active, std::nullopt);
        const auto target = finished.request.target;
        if (finished.committed || (runtimeSucceeded && IsSealed(target)) ||
            finished.request.kind == RequestKind::Automatic) {
            Finish(target);
        } else {
            Restore(finished.snapshot, !IsSealed(target));
        }
        if (finished.bufferedReverse && finished.bufferedReverse->target != m_stable) {
            m_desired = finished.bufferedReverse->target;
            m_pending = std::move(*finished.bufferedReverse);
        }
    }

    void Protocol::Abort(bool forceDesired, bool preserveHelmetHandoff, bool notifyHeadlampRollback)
    {
        if (!m_active) return;
        const auto interrupted = *std::exchange(m_active, std::nullopt);
        ForgetPausedScene(interrupted.sceneHandle);
        m_runtime.StopTransitionAudio();
        m_runtime.StopTransition(interrupted.sceneHandle);

        if (interrupted.committed || forceDesired) Finish(interrupted.request.target, !preserveHelmetHandoff);
        else Restore(interrupted.snapshot, notifyHeadlampRollback && !IsSealed(interrupted.request.target));
    }

    void Protocol::EndHelmetHold(bool restoreStow)
    {
        if (!m_helmetHoldSceneHandle) return;
        const auto handle = std::exchange(m_helmetHoldSceneHandle, 0);
        ForgetPausedScene(handle);
        m_helmetHoldCarrier = HelmetCarrier::Hip;
        m_helmetHoldEntered = false;
        m_helmetHoldReleasing = false;
        m_helmetHoldRedirectInFlight = false;
        if (restoreStow && m_stable == TargetState::Unsealed) m_runtime.SetStowedHelmetVisible(true);
        m_runtime.StopTransition(handle);
    }

    bool Protocol::TrySwitchPerspective(bool toFirstPerson)
    {
        if (m_runtime.HelmetPresentationExcluded()) return false;
        if (!m_active || m_active->redirectInFlight || m_pausedSceneHandle == m_active->sceneHandle) {
            return false;
        }
        const bool postCommitRemoval = m_active->committed &&
            !IsSealed(m_active->request.target) &&
            m_active->carrier == HelmetCarrier::Hand &&
            !m_active->holdingHelmet;
        if (m_active->committed && !postCommitRemoval) {
            return false;
        }
        const auto handle = m_active->sceneHandle;
        if (!m_runtime.SwitchPerspective(handle, toFirstPerson, m_active->request, m_active->committed)) {
            return false;
        }
        m_active->redirectInFlight = true;
        return true;
    }

    void Protocol::Interrupt(InterruptReason reason, bool forceDesired)
    {
        if (!forceDesired) {
            if (reason == InterruptReason::Dialogue && HoldForDialogue()) return;
            if (reason == InterruptReason::PhotoMode && HoldForPhotoMode()) return;
            if (reason == InterruptReason::CameraChanged && TrySwitchPerspective(false)) return;
        }
        m_runtime.SetHairFade(1.0F, kHairFadeInSeconds);
        m_runtime.StopTransitionAudio();
        EndHelmetHold(true);
        // Transient blockers retry an uncommitted manual transition; AutoPolicy
        // re-evaluates automatic transitions naturally once busy clears.
        const bool transient = reason != InterruptReason::Loading && reason != InterruptReason::CellChanged &&
            reason != InterruptReason::EquipmentChanged && reason != InterruptReason::CameraChanged;
        std::optional<Request> retry;
        if (transient && !forceDesired && m_active && !m_active->committed && !m_active->holdingHelmet &&
            m_active->request.kind == RequestKind::Manual) {
            retry = m_active->request;
            retry->fromHelmetHold = false;
        }
        Abort(forceDesired);
        if (retry) {
            m_desired = retry->target;
            m_pending = std::move(*retry);
        }
    }

    bool Protocol::PauseScene(std::int32_t handle)
    {
        if (!handle) return false;
        if (m_pausedSceneHandle == handle) return true;
        const auto speed = m_runtime.SceneSpeed(handle);
        if (!std::isfinite(speed) || speed <= 0.0F || !m_runtime.SetSceneSpeed(handle, 0.0F)) return false;
        m_pausedSceneHandle = handle;
        m_pausedResumeSpeed = speed;
        return true;
    }

    bool Protocol::HoldForDialogue()
    {
        if (m_runtime.VisualSealed()) return false;
        const auto handle = m_active && m_active->committed && m_active->holdingHelmet &&
            m_active->request.target == TargetState::Unsealed ? m_active->sceneHandle :
            (m_helmetHoldEntered ? m_helmetHoldSceneHandle : 0);
        if (!PauseScene(handle)) return false;
        m_dialoguePaused = true;
        return true;
    }

    bool Protocol::HoldForPhotoMode()
    {
        const auto handle = m_active ? m_active->sceneHandle : m_helmetHoldSceneHandle;
        if (!PauseScene(handle)) return false;
        m_photoModePaused = true;
        return true;
    }

    void Protocol::ForgetPausedScene(std::int32_t handle)
    {
        if (m_pausedSceneHandle == handle) {
            m_pausedSceneHandle = 0;
            m_dialoguePaused = false;
            m_photoModePaused = false;
        }
    }

    void Protocol::ResetForLoad()
    {
        m_active.reset();
        m_pending.reset();
        m_helmetHoldSceneHandle = 0;
        m_helmetHoldCarrier = HelmetCarrier::Hip;
        m_helmetHoldEntered = false;
        m_helmetHoldReleasing = false;
        m_helmetHoldRedirectInFlight = false;
        m_deferredSceneEvents.clear();
        m_sceneStartInProgress = false;
        m_pausedSceneHandle = 0;
        m_dialoguePaused = false;
        m_photoModePaused = false;
        m_phase = Phase::Reconciling;
    }

    void Protocol::Reconcile(std::optional<TargetState> forcedState)
    {
        if (m_runtime.HelmetPresentationExcluded()) {
            const auto transition = m_active ? m_active->sceneHandle : 0;
            const auto hold = m_helmetHoldSceneHandle;
            ResetForLoad();
            m_runtime.StopTransitionAudio();
            if (transition) m_runtime.StopTransition(transition);
            if (hold) m_runtime.StopTransition(hold);
            m_runtime.SetHairFade(1.0F, 0.0F);
            m_runtime.SetStowedHelmetVisible(false);
            m_stable = m_desired = TargetFor(m_runtime.VisualSealed());
            m_phase = StablePhase(m_stable);
            return;
        }
        AbandonAll(false);

        const auto resolved = forcedState.value_or(TargetFor(m_runtime.VisualSealed()));
        m_runtime.SetVisualSealed(IsSealed(resolved));
        m_runtime.SetStowedHelmetVisible(!IsSealed(resolved));
        m_stable = m_desired = resolved;
        m_phase = StablePhase(resolved);
    }

    Status Protocol::GetStatus() const
    {
        Status status{
            .phase = m_phase,
            .stable = m_stable,
            .desired = m_desired,
            .helmetHoldSceneHandle = m_helmetHoldSceneHandle,
            .holdingHelmet = m_helmetHoldEntered,
            .helmetHoldReleasing = m_helmetHoldReleasing,
            .pending = m_pending,
            .dialogueHeld = m_pausedSceneHandle != 0 && m_dialoguePaused,
            .photoModeHeld = m_pausedSceneHandle != 0 && m_photoModePaused,
            .carrier = m_helmetHoldSceneHandle ? m_helmetHoldCarrier
                : (IsSealed(m_stable) ? HelmetCarrier::Head : HelmetCarrier::Hip),
            .redirecting = m_helmetHoldRedirectInFlight
        };
        if (m_active) {
            status.active = m_active->request;
            status.sceneHandle = m_active->sceneHandle;
            status.committed = m_active->committed;
            status.holdingHelmet = m_active->holdingHelmet;
            status.carrier = m_active->carrier;
            status.commitLocked = m_active->commitLocked;
            status.redirecting = m_active->redirectInFlight;
        }
        return status;
    }
}
