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
            }
            EndHelmetHold(true);
            return true;
        }
        if (m_active || m_pending || m_stable != TargetState::Unsealed || m_desired != TargetState::Unsealed ||
            m_runtime.VisualSealed()) {
            m_runtime.Notify("UNSEAL HELMET FIRST");
            return false;
        }

        m_helmetHoldEntered = false;
        m_helmetHoldReleasing = false;
        const auto handle = StartScene(nullptr);
        if (!handle) {
            m_runtime.Notify("HELMET HOLD UNAVAILABLE");
            return false;
        }
        m_helmetHoldSceneHandle = handle;
        ReplayDeferredSceneEvents(handle);
        return true;
    }

    void Protocol::Submit(Request request)
    {
        if (m_runtime.HelmetPresentationExcluded()) return;

        if (request.target == TargetState::Sealed && m_helmetHoldSceneHandle) {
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
            if (request.kind == RequestKind::Manual) m_active->request.kind = RequestKind::Manual;
            m_desired = request.target;
            return;
        }

        // A second manual press countermands the motion in progress: before the
        // commit cue it restores the starting state; after commit it finalizes
        // the visible state and queues the inverse as soon as OSF releases the actor.
        if (request.kind == RequestKind::Manual) {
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

        if (request.instant) {
            Snap(request.target);
        }
    }

    void Protocol::Snap(TargetState target)
    {
        if (m_runtime.HelmetPresentationExcluded()) return;
        AbandonAll();
        Finish(target);
    }

    void Protocol::AbortUnseal()
    {
        if (m_runtime.HelmetPresentationExcluded()) return;
        EndHelmetHold(true);
        if (m_pending && m_pending->target == TargetState::Unsealed) {
            m_pending.reset();
            m_desired = m_stable;
        }
        if (m_active && m_active->request.target == TargetState::Unsealed) {
            Abort(false);
        }
    }

    void Protocol::AbandonAll()
    {
        m_runtime.SetHairFade(1.0F, kHairFadeInSeconds);
        EndHelmetHold(false);
        Abort(false);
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
            Finish(request.target);
            return;
        }

        if (!context.animationAvailable) {
            if (request.kind == RequestKind::Automatic) {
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
                Finish(request.target);
            } else {
                Restore(snapshot);
                m_runtime.Notify("HELMET ANIMATION FAILED");
            }
            return;
        }

        m_phase = sealing ? Phase::Sealing : Phase::Unsealing;
        m_active = Transition{ .request = request, .snapshot = snapshot, .sceneHandle = handle };
        ReplayDeferredSceneEvents(handle);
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

        auto& holding = hold ? m_helmetHoldEntered : m_active->holdingHelmet;
        if (cue == "suitprotocol.hold.enter") {
            holding = true;
            m_runtime.SetStowedHelmetVisible(false);
        } else if (cue == "suitprotocol.hold.exit") {
            holding = false;
        } else if (cue == "suitprotocol.stow.suspend") {
            m_runtime.SetStowedHelmetVisible(false);
        } else if (cue == "suitprotocol.stow.resume") {
            holding = false;
            m_runtime.SetStowedHelmetVisible(true);
        } else if (cue == "suitprotocol.stow.handoff") {
            holding = false;
            m_runtime.BeginStowedHelmetHandoff();
        }
        if (m_dialoguePaused && m_pausedSceneHandle == sceneHandle && !holding) {
            Interrupt(InterruptReason::ExternalScene);
            return;
        }
        if (hold) return;

        if (cue == "suitprotocol.hair.fade_out") {
            m_runtime.SetHairFade(0.0F, kHairFadeOutSeconds);
        } else if (cue == "suitprotocol.hair.fade_hidden") {
            m_runtime.SetHairFade(0.0F, 0.0F);
        } else if (cue == "suitprotocol.hair.fade_in") {
            m_runtime.SetHairFade(1.0F, kHairFadeInSeconds);
        } else if (cue == "suitprotocol.helmet.show_head") {
            m_runtime.SetVisualSealed(true);
        } else if (cue == "suitprotocol.helmet.hide_head") {
            m_runtime.SetVisualSealed(false);
        } else if (cue == "suitprotocol.transition.commit" && !m_active->committed) {
            m_active->committed = true;
            m_runtime.SetVisualSealed(IsSealed(m_active->request.target));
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
    }

    void Protocol::Restore(const Snapshot& snapshot)
    {
        Settle(snapshot.stable, snapshot.visualSealed, !IsSealed(snapshot.stable));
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
            m_helmetHoldEntered = false;
            m_helmetHoldReleasing = false;
            if (m_stable == TargetState::Unsealed && m_desired == TargetState::Unsealed) m_runtime.SetStowedHelmetVisible(true);
            return;
        }
        if (!m_active || m_active->sceneHandle != sceneHandle) return;

        const auto finished = *std::exchange(m_active, std::nullopt);
        const auto target = finished.request.target;
        if (finished.committed || (runtimeSucceeded && IsSealed(target)) ||
            finished.request.kind == RequestKind::Automatic) {
            Finish(target);
        } else {
            Restore(finished.snapshot);
        }
    }

    void Protocol::Abort(bool forceDesired, bool preserveHelmetHandoff)
    {
        if (!m_active) return;
        const auto interrupted = *std::exchange(m_active, std::nullopt);
        ForgetPausedScene(interrupted.sceneHandle);
        m_runtime.StopTransition(interrupted.sceneHandle);

        if (interrupted.committed || forceDesired) Finish(interrupted.request.target, !preserveHelmetHandoff);
        else Restore(interrupted.snapshot);
    }

    void Protocol::EndHelmetHold(bool restoreStow)
    {
        if (!m_helmetHoldSceneHandle) return;
        const auto handle = std::exchange(m_helmetHoldSceneHandle, 0);
        ForgetPausedScene(handle);
        m_helmetHoldEntered = false;
        m_helmetHoldReleasing = false;
        if (restoreStow && m_stable == TargetState::Unsealed) m_runtime.SetStowedHelmetVisible(true);
        m_runtime.StopTransition(handle);
    }

    void Protocol::Interrupt(InterruptReason reason, bool forceDesired)
    {
        if (!forceDesired) {
            if (reason == InterruptReason::Dialogue && HoldForDialogue()) return;
            if (reason == InterruptReason::PhotoMode && HoldForPhotoMode()) return;
        }
        m_runtime.SetHairFade(1.0F, kHairFadeInSeconds);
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
        m_helmetHoldEntered = false;
        m_helmetHoldReleasing = false;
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
            if (transition) m_runtime.StopTransition(transition);
            if (hold) m_runtime.StopTransition(hold);
            m_runtime.SetHairFade(1.0F, 0.0F);
            m_runtime.SetStowedHelmetVisible(false);
            m_stable = m_desired = TargetFor(m_runtime.VisualSealed());
            m_phase = StablePhase(m_stable);
            return;
        }
        AbandonAll();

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
            .photoModeHeld = m_pausedSceneHandle != 0 && m_photoModePaused
        };
        if (m_active) {
            status.active = m_active->request;
            status.sceneHandle = m_active->sceneHandle;
            status.committed = m_active->committed;
            status.holdingHelmet = m_active->holdingHelmet;
        }
        return status;
    }
}
