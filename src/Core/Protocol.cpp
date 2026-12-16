#include "Core/Protocol.h"

#include <cmath>
#include <utility>

namespace SuitProtocol
{
    namespace
    {
        struct RedirectSpec
        {
            TargetState stable;
            TargetState target;
            HelmetCarrier carrier;
            bool committed;
            bool restoreHair;
            bool startUnseal;
        };

        constexpr RedirectSpec SpecForRedirect(RedirectKind kind) noexcept
        {
            switch (kind) {
            case RedirectKind::LowerToStow:
                return { TargetState::Unsealed, TargetState::Unsealed, HelmetCarrier::Hand, true,  true,  false };
            case RedirectKind::FastRemoveFromHead:
                return { TargetState::Sealed,   TargetState::Unsealed, HelmetCarrier::Head, false, false, true  };
            case RedirectKind::RaiseFromHand:
                return { TargetState::Unsealed, TargetState::Sealed,   HelmetCarrier::Hand, false, false, false };
            case RedirectKind::QuickPickupFromHip:
                return { TargetState::Unsealed, TargetState::Sealed,   HelmetCarrier::Hip,  false, false, false };
            }
            return { TargetState::Unsealed, TargetState::Sealed, HelmetCarrier::Hand, false, false, false };
        }
    }

    template <class Fn>
    auto Protocol::CallWithDeferredEvents(Fn&& fn) -> decltype(fn())
    {
        // OSF can emit lifecycle events synchronously, before the call returns.
        // OnCue/OnNodeTransition/OnSceneEnd defer those until state is installed.
        m_deferredSceneEvents.clear();
        m_sceneStartInProgress = true;
        decltype(fn()) result{};
        try {
            result = fn();
        } catch (...) {
            // Treat a failed runtime call like a rejected operation, including any
            // events it already emitted. Callers apply their existing fallback.
        }
        m_sceneStartInProgress = false;
        if (!result) m_deferredSceneEvents.clear();
        return result;
    }

    bool Protocol::HasInFlightReplacement(std::int32_t handle) const noexcept
    {
        return m_inFlightReplacement && (!handle || m_inFlightReplacement->handle == handle);
    }

    std::int32_t Protocol::StartScene(const Request* transition)
    {
        return CallWithDeferredEvents([&] {
            return transition ? m_runtime.StartTransition(*transition) : m_runtime.StartHelmetHold();
        });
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

    void Protocol::CommitInFlightReplacement(std::int32_t handle)
    {
        if (!m_inFlightReplacement || m_inFlightReplacement->handle != handle) return;
        const auto committed = *std::exchange(m_inFlightReplacement, std::nullopt);
        if (committed.kind == InFlightReplacement::Kind::ActiveRedirect) {
            const auto spec = SpecForRedirect(committed.redirectKind);
            if (spec.restoreHair) m_runtime.SetHairFade(1.0F, kHairFadeInSeconds);
            if (spec.startUnseal) m_runtime.OnUnsealStarted();
        }
        if (m_active && m_active->sceneHandle == handle) {
            FlushBufferedReverse();
        }
    }

    void Protocol::HandleFailedReplacement()
    {
        if (!m_inFlightReplacement) return;
        const auto failed = *std::exchange(m_inFlightReplacement, std::nullopt);
        std::optional<Request> bufferedReverse;
        if (m_active && m_active->sceneHandle == failed.handle) {
            bufferedReverse = std::exchange(m_active->bufferedReverse, std::nullopt);
        }

        switch (failed.kind) {
        case InFlightReplacement::Kind::ActiveRedirect: {
            m_stable = failed.prevStable;
            m_phase = failed.prevPhase;
            m_active = failed.prevActive;
            if (m_active) m_active->bufferedReverse.reset();

            Request next = bufferedReverse.value_or(failed.targetRequest);
            m_runtime.StopTransitionAudio();
            const bool preserveHold = !failed.urgent && next.target == TargetState::Sealed &&
                m_active && m_active->holdingHelmet;
            next.fromHelmetHold = preserveHold;
            m_pending.reset();
            Abort(false, preserveHold);
            QueuePending(std::move(next));
            break;
        }
        case InFlightReplacement::Kind::PromoteHoldToSeal: {
            m_stable = failed.prevStable;
            m_phase = failed.prevPhase;
            m_active.reset();
            m_helmetHold = failed.prevHold;

            Request next = bufferedReverse.value_or(failed.targetRequest);
            next.fromHelmetHold = false;
            m_runtime.StopTransitionAudio();
            EndHelmetHold(true);
            m_pending.reset();
            QueuePending(std::move(next));
            break;
        }
        case InFlightReplacement::Kind::HoldRelease: {
            m_helmetHold = failed.prevHold;
            m_runtime.StopTransitionAudio();
            EndHelmetHold(true);
            break;
        }
        case InFlightReplacement::Kind::PerspectiveSwitch: {
            if (failed.toFirstPerson) {
                if (m_active && m_active->sceneHandle == failed.handle) {
                    m_active->perspectiveSwitchDeclined = true;
                    if (bufferedReverse) m_active->bufferedReverse = std::move(bufferedReverse);
                    FlushBufferedReverse();
                }
            } else {
                // The old 1P scene cannot continue in 3P. Keep any newer toggle.
                m_runtime.SetHairFade(1.0F, kHairFadeInSeconds);
                Abort(false);
                if (bufferedReverse) QueuePending(std::move(*bufferedReverse));
            }
            break;
        }
        }
    }

    bool Protocol::ToggleHelmetHold()
    {
        if (m_runtime.HelmetPresentationExcluded()) return false;
        if (m_helmetHold.sceneHandle) {
            if (m_helmetHold.releasing) return true;
            const auto handle = m_helmetHold.sceneHandle;
            if (!HasInFlightReplacement() && m_pausedSceneHandle != handle) {
                const auto prevHold = m_helmetHold;
                bool accepted = false;
                if (m_helmetHold.entered) {
                    accepted = CallWithDeferredEvents([&] { return m_runtime.AdvanceHelmetHold(handle); });
                } else if (m_helmetHold.carrier == HelmetCarrier::Hand) {
                    const RedirectPlan plan{
                        .kind = RedirectKind::LowerToStow,
                        .request = Request{ .target = TargetState::Unsealed, .kind = RequestKind::Manual }
                    };
                    accepted = CallWithDeferredEvents([&] { return m_runtime.RedirectTransition(handle, plan); });
                }
                if (accepted) {
                    m_helmetHold.releasing = true;
                    m_inFlightReplacement = InFlightReplacement{
                        .kind = InFlightReplacement::Kind::HoldRelease,
                        .handle = handle,
                        .prevStable = m_stable,
                        .prevPhase = m_phase,
                        .prevHold = prevHold
                    };
                    ReplayDeferredSceneEvents(handle);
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

        m_helmetHold.Reset();
        const auto handle = StartScene(nullptr);
        if (!handle) {
            m_runtime.Notify("HELMET HOLD UNAVAILABLE");
            return false;
        }
        m_helmetHold.sceneHandle = handle;
        ReplayDeferredSceneEvents(handle);
        return true;
    }

    bool Protocol::PromoteHelmetHoldToSeal(Request request, bool urgent)
    {
        if (!m_helmetHold.sceneHandle || request.instant || HasInFlightReplacement()) return false;
        const auto handle = m_helmetHold.sceneHandle;
        std::optional<RedirectKind> kind;
        const HelmetCarrier carrier = m_helmetHold.carrier;
        if (m_helmetHold.carrier == HelmetCarrier::Hand) {
            kind = RedirectKind::RaiseFromHand;
            request.fromHelmetHold = true;
        } else if (m_helmetHold.carrier == HelmetCarrier::Hip && m_helmetHold.releasing) {
            kind = RedirectKind::QuickPickupFromHip;
            request.fromHelmetHold = false;
        }
        if (!kind) return false;

        const auto prevStable = m_stable;
        const auto prevPhase = m_phase;
        const auto prevHold = m_helmetHold;
        const bool wasPaused = m_pausedSceneHandle == handle;
        const float resumeSpeed = m_pausedResumeSpeed;
        const bool accepted = CallWithDeferredEvents([&] {
            return m_runtime.RedirectTransition(handle, { .kind = *kind, .request = request, .urgent = urgent });
        });
        if (!accepted) return false;
        ForgetPausedScene(handle);
        if (wasPaused) m_runtime.SetSceneSpeed(handle, resumeSpeed);

        m_helmetHold.Reset();
        m_pending.reset();
        m_desired = TargetState::Sealed;
        m_phase = Phase::Sealing;
        m_active = Transition{
            .request = request,
            .snapshot = { .stable = m_stable, .visualSealed = m_runtime.VisualSealed() },
            .sceneHandle = handle,
            .carrier = carrier
        };
        m_inFlightReplacement = InFlightReplacement{
            .kind = InFlightReplacement::Kind::PromoteHoldToSeal,
            .handle = handle,
            .redirectKind = *kind,
            .targetRequest = std::move(request),
            .urgent = urgent,
            .prevStable = prevStable,
            .prevPhase = prevPhase,
            .prevHold = prevHold
        };
        ReplayDeferredSceneEvents(handle);
        return true;
    }

    bool Protocol::TryRedirectActive(RedirectKind kind, Request request, bool urgent)
    {
        if (!m_active || HasInFlightReplacement()) return false;
        const auto handle = m_active->sceneHandle;
        const bool wasPaused = m_pausedSceneHandle == handle;
        const float resumeSpeed = m_pausedResumeSpeed;
        const bool accepted = CallWithDeferredEvents([&] {
            return m_runtime.RedirectTransition(handle, { .kind = kind, .request = request, .urgent = urgent });
        });
        if (!accepted) return false;
        ForgetPausedScene(handle);
        if (wasPaused) m_runtime.SetSceneSpeed(handle, resumeSpeed);

        const auto prevStable = m_stable;
        const auto prevPhase = m_phase;
        const auto prevActive = m_active;
        const auto spec = SpecForRedirect(kind);

        m_pending.reset();
        m_stable = spec.stable;
        m_desired = spec.target;
        m_phase = IsSealed(spec.target) ? Phase::Sealing : Phase::Unsealing;
        m_active->snapshot = { .stable = spec.stable, .visualSealed = IsSealed(spec.stable) };
        m_active->request = request;
        m_active->carrier = spec.carrier;
        m_active->committed = spec.committed;
        m_active->holdingHelmet = false;
        m_active->commitLocked = false;
        m_active->perspectiveSwitchDeclined = false;
        m_active->bufferedReverse.reset();
        m_inFlightReplacement = InFlightReplacement{
            .kind = InFlightReplacement::Kind::ActiveRedirect,
            .handle = handle,
            .redirectKind = kind,
            .targetRequest = std::move(request),
            .urgent = urgent,
            .prevStable = prevStable,
            .prevPhase = prevPhase,
            .prevActive = prevActive
        };
        ReplayDeferredSceneEvents(handle);
        return true;
    }

    void Protocol::QueuePending(Request request)
    {
        if (request.target == m_stable) {
            if (m_pending && m_pending->fromHelmetHold) m_runtime.SetStowedHelmetVisible(true);
            m_desired = m_stable;
            m_pending.reset();
            return;
        }
        if (m_pending) {
            request.fromHelmetHold |= m_pending->fromHelmetHold;
            if (m_pending->kind == RequestKind::Manual) request.kind = RequestKind::Manual;
            request.allowInDialogue |= m_pending->allowInDialogue;
        }
        m_desired = request.target;
        m_pending = std::move(request);
    }

    void Protocol::BufferReverse(Request request, bool boostSeatingSpeed)
    {
        if (!m_active) return;
        if (boostSeatingSpeed && !m_active->bufferedReverse && m_pausedSceneHandle != m_active->sceneHandle) {
            const auto currentSpeed = m_runtime.SceneSpeed(m_active->sceneHandle);
            m_active->preBoostSpeed = (std::isfinite(currentSpeed) && currentSpeed > 0.0F) ? currentSpeed : 1.0F;
        }
        m_active->bufferedReverse = std::move(request);
        m_desired = m_active->bufferedReverse->target;
        if (boostSeatingSpeed && m_pausedSceneHandle != m_active->sceneHandle) {
            m_runtime.SetSceneSpeed(m_active->sceneHandle, 1.25F);
        }
    }

    void Protocol::ClearBufferedReverse()
    {
        if (!m_active || !m_active->bufferedReverse) return;
        m_active->bufferedReverse.reset();
        if (m_active->commitLocked && m_pausedSceneHandle != m_active->sceneHandle) {
            m_runtime.SetSceneSpeed(m_active->sceneHandle, m_active->preBoostSpeed);
        }
        m_desired = m_active->request.target;
    }

    std::optional<Request> Protocol::ManualRecoveryIntent() const
    {
        if (!m_active) return std::nullopt;
        if (m_active->bufferedReverse) {
            if (m_active->bufferedReverse->kind != RequestKind::Manual) return std::nullopt;
            Request intent = *m_active->bufferedReverse;
            intent.fromHelmetHold = false;
            return intent;
        }
        if (!m_active->committed && !m_active->holdingHelmet &&
            m_active->request.kind == RequestKind::Manual) {
            Request intent = m_active->request;
            intent.fromHelmetHold = false;
            return intent;
        }
        return std::nullopt;
    }

    void Protocol::FlushBufferedReverse()
    {
        if (!m_active || m_active->commitLocked || HasInFlightReplacement() || !m_active->bufferedReverse) return;
        auto next = *std::exchange(m_active->bufferedReverse, std::nullopt);
        if (next.target != m_active->request.target) Submit(std::move(next));
    }

    void Protocol::Submit(Request request)
    {
        if (m_runtime.HelmetPresentationExcluded()) return;

        if (request.target == TargetState::Sealed && m_helmetHold.sceneHandle) {
            if (!request.instant && PromoteHelmetHoldToSeal(request, false)) return;
            request.fromHelmetHold = m_helmetHold.entered;
            EndHelmetHold(!request.fromHelmetHold);
        }

        if (!m_active) {
            QueuePending(std::move(request));
            return;
        }

        if (request.target == m_active->request.target) {
            ClearBufferedReverse();
            if (request.kind == RequestKind::Manual) {
                m_active->request.kind = RequestKind::Manual;
                if (request.allowInDialogue) m_active->request.allowInDialogue = true;
            }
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
                BufferReverse(std::move(request), true);
                return;
            }
            if (HasInFlightReplacement(m_active->sceneHandle)) {
                BufferReverse(std::move(request), false);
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
            QueuePending(std::move(request));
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
        if (m_helmetHold.sceneHandle) {
            if (m_helmetHold.carrier == HelmetCarrier::Hand &&
                PromoteHelmetHoldToSeal(Request{ .target = TargetState::Sealed, .kind = RequestKind::Automatic }, true)) {
                return;
            }
            m_runtime.StopTransitionAudio();
            EndHelmetHold(true);
        }
        if (m_pending && m_pending->target == TargetState::Unsealed) {
            m_pending.reset();
            if (!m_active) m_desired = m_stable;
        }
        if (m_active && m_active->bufferedReverse &&
            m_active->bufferedReverse->target == TargetState::Unsealed) {
            ClearBufferedReverse();
        }
        if (m_active && m_active->request.target == TargetState::Unsealed) {
            if (m_active->carrier == HelmetCarrier::Hand && !HasInFlightReplacement(m_active->sceneHandle) &&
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
            if (m_active || m_pending || m_helmetHold.sceneHandle || m_phase == Phase::Reconciling ||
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
            m_runtime.SetStowedHelmetVisible(!IsSealed(m_stable) && !m_helmetHold.entered);
        }

        if (m_inFlightReplacement) {
            const auto handle = m_inFlightReplacement->handle;
            switch (m_runtime.PollNodeTransition(handle)) {
            case NodeTransitionState::Pending:
                break;
            case NodeTransitionState::Committed:
                CommitInFlightReplacement(handle);
                break;
            case NodeTransitionState::Failed:
                HandleFailedReplacement();
                break;
            }
        }

        if (m_dialoguePaused && !context.dialogue) m_dialoguePaused = false;
        if (m_photoModePaused && !context.photoMode) m_photoModePaused = false;
        if (m_pausedSceneHandle && !m_dialoguePaused && !m_photoModePaused) {
            const auto handle = std::exchange(m_pausedSceneHandle, 0);
            // Restore only a pause we still own; settle if the scene was changed externally.
            const auto speed = m_runtime.SceneSpeed(handle);
            const bool stableForResume = context.playerStable ||
                (context.dialogue && m_active && m_active->sceneHandle == handle && m_active->request.allowInDialogue);
            if (!stableForResume || !context.animationAvailable || !std::isfinite(speed) || speed < 0.0F ||
                (speed == 0.0F && !m_runtime.SetSceneSpeed(handle, m_pausedResumeSpeed))) {
                Interrupt(InterruptReason::ExternalScene);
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
            const bool stableForRequest = context.playerStable || (context.dialogue && request.allowInDialogue);
            if (!stableForRequest) return;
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
        CommitInFlightReplacement(sceneHandle);
    }

    void Protocol::OnCue(std::int32_t sceneHandle, std::string_view cue)
    {
        if (m_runtime.HelmetPresentationExcluded()) return;
        if (m_sceneStartInProgress) {
            m_deferredSceneEvents.push_back({ .sceneHandle = sceneHandle, .cue = std::string(cue) });
            return;
        }
        const bool hold = m_helmetHold.sceneHandle && m_helmetHold.sceneHandle == sceneHandle;
        if (!hold && (!m_active || m_active->sceneHandle != sceneHandle)) return;
        // Ignore stale cues emitted by the outgoing node while an in-session node replacement is preparing.
        if (HasInFlightReplacement(sceneHandle)) return;

        auto& holding = hold ? m_helmetHold.entered : m_active->holdingHelmet;
        auto& carrier = hold ? m_helmetHold.carrier : m_active->carrier;
        if (cue == "suitprotocol.hold.enter") {
            holding = true;
            carrier = HelmetCarrier::Hand;
            m_runtime.SetStowedHelmetVisible(false);
        } else if (cue == "suitprotocol.hold.exit") {
            holding = false;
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
        } else if (cue == "suitprotocol.transition.commit" && !m_active->committed) {
            m_active->committed = true;
            m_active->carrier = IsSealed(m_active->request.target) ? HelmetCarrier::Head : HelmetCarrier::Hand;
            m_runtime.SetVisualSealed(IsSealed(m_active->request.target));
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
        if (HasInFlightReplacement(sceneHandle)) {
            const auto failed = *std::exchange(m_inFlightReplacement, std::nullopt);
            // Preparation can terminate the source without ever entering the target.
            // Settle only the source, then retry from the resulting stable state.
            if (m_active && m_active->sceneHandle == sceneHandle &&
                (failed.kind == InFlightReplacement::Kind::ActiveRedirect ||
                 failed.kind == InFlightReplacement::Kind::PromoteHoldToSeal)) {
                auto next = m_active->bufferedReverse.value_or(failed.targetRequest);
                next.fromHelmetHold = false;
                m_active.reset();
                if (failed.prevActive) {
                    SettleInterrupted(*failed.prevActive);
                } else {
                    Finish(failed.prevStable);
                }
                QueuePending(std::move(next));
                return;
            }
        }
        if (m_helmetHold.sceneHandle && m_helmetHold.sceneHandle == sceneHandle) {
            m_helmetHold.Reset();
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
        if (finished.bufferedReverse) {
            QueuePending(std::move(*finished.bufferedReverse));
        }
    }

    void Protocol::Abort(bool forceDesired, bool preserveHelmetHandoff, bool notifyHeadlampRollback)
    {
        if (!m_active) return;
        const auto interrupted = *std::exchange(m_active, std::nullopt);
        if (HasInFlightReplacement(interrupted.sceneHandle)) m_inFlightReplacement.reset();
        ForgetPausedScene(interrupted.sceneHandle);
        m_runtime.StopTransitionAudio();
        m_runtime.StopTransition(interrupted.sceneHandle);

        SettleInterrupted(interrupted, forceDesired, preserveHelmetHandoff, notifyHeadlampRollback);
    }

    void Protocol::SettleInterrupted(const Transition& interrupted, bool forceDesired, bool preserveHelmetHandoff,
        bool notifyHeadlampRollback)
    {
        if (interrupted.committed || forceDesired) Finish(interrupted.request.target, !preserveHelmetHandoff);
        else Restore(interrupted.snapshot, notifyHeadlampRollback && !IsSealed(interrupted.request.target));
    }

    void Protocol::EndHelmetHold(bool restoreStow)
    {
        if (!m_helmetHold.sceneHandle) return;
        const auto handle = m_helmetHold.sceneHandle;
        m_helmetHold.Reset();
        if (HasInFlightReplacement(handle)) m_inFlightReplacement.reset();
        ForgetPausedScene(handle);
        if (restoreStow && m_stable == TargetState::Unsealed) m_runtime.SetStowedHelmetVisible(true);
        m_runtime.StopTransition(handle);
    }

    bool Protocol::TrySwitchPerspective(bool toFirstPerson)
    {
        if (m_runtime.HelmetPresentationExcluded()) return false;
        if (!m_active || HasInFlightReplacement() || m_pausedSceneHandle == m_active->sceneHandle) {
            return false;
        }
        if (toFirstPerson && m_active->perspectiveSwitchDeclined) {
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
        const bool accepted = CallWithDeferredEvents([&] {
            return m_runtime.SwitchPerspective(handle, toFirstPerson, m_active->request, m_active->committed);
        });
        if (!accepted) return false;

        m_inFlightReplacement = InFlightReplacement{
            .kind = InFlightReplacement::Kind::PerspectiveSwitch,
            .handle = handle,
            .toFirstPerson = toFirstPerson,
            .prevStable = m_stable,
            .prevPhase = m_phase
        };
        ReplayDeferredSceneEvents(handle);
        return true;
    }

    void Protocol::Interrupt(InterruptReason reason, bool forceDesired)
    {
        if (!forceDesired) {
            if (reason == InterruptReason::Dialogue) {
                if (m_active && m_active->request.allowInDialogue) return;
                if (HoldForDialogue()) return;
            }
            if (reason == InterruptReason::PhotoMode && HoldForPhotoMode()) return;
            if (reason == InterruptReason::CameraChanged && TrySwitchPerspective(false)) return;
        }
        m_runtime.SetHairFade(1.0F, kHairFadeInSeconds);
        m_runtime.StopTransitionAudio();
        EndHelmetHold(true);
        // Transient blockers recover the latest manual intent (including a buffered
        // reversal) after abort; AutoPolicy re-evaluates automatic transitions once busy clears.
        const bool transient = reason != InterruptReason::Loading && reason != InterruptReason::CellChanged &&
            reason != InterruptReason::EquipmentChanged && reason != InterruptReason::CameraChanged;
        std::optional<Request> retry;
        if (transient && !forceDesired) {
            retry = ManualRecoveryIntent();
        }
        Abort(forceDesired);
        if (retry) {
            QueuePending(std::move(*retry));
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
            (m_helmetHold.entered ? m_helmetHold.sceneHandle : 0);
        if (!PauseScene(handle)) return false;
        m_dialoguePaused = true;
        return true;
    }

    bool Protocol::HoldForPhotoMode()
    {
        const auto handle = m_active ? m_active->sceneHandle : m_helmetHold.sceneHandle;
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
        m_helmetHold.Reset();
        m_inFlightReplacement.reset();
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
            const auto hold = m_helmetHold.sceneHandle;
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
            .helmetHoldSceneHandle = m_helmetHold.sceneHandle,
            .holdingHelmet = m_helmetHold.entered,
            .helmetHoldReleasing = m_helmetHold.releasing,
            .pending = m_pending,
            .dialogueHeld = m_pausedSceneHandle != 0 && m_dialoguePaused,
            .photoModeHeld = m_pausedSceneHandle != 0 && m_photoModePaused,
            .carrier = m_helmetHold.sceneHandle ? m_helmetHold.carrier
                : (IsSealed(m_stable) ? HelmetCarrier::Head : HelmetCarrier::Hip),
            .redirecting = HasInFlightReplacement()
        };
        if (m_active) {
            status.active = m_active->request;
            status.sceneHandle = m_active->sceneHandle;
            status.committed = m_active->committed;
            status.holdingHelmet = m_active->holdingHelmet;
            status.carrier = m_active->carrier;
            status.commitLocked = m_active->commitLocked;
        }
        return status;
    }
}
