#include "Core/Protocol.h"

#include <cmath>

namespace SuitProtocol
{
    Protocol::Protocol(IRuntime& runtime, ProtocolConfig config, Actor actor) :
        m_runtime(runtime), m_config(config), m_actor(actor) {}

    void Protocol::Queue(Request request)
    {
        // A same-target request is not automatically stronger. In particular,
        // ordinary policy must never downgrade a critical pending safety seal.
        if (m_pending && request.priority < m_pending->priority) return;
        // The deferral clock belongs to the target, not to one submission:
        // a vanilla decision reasserted every frame must still time out.
        if (!m_pending || m_pending->target != request.target) m_pendingSince = -1.0;
        m_desired = request.target;
        m_pending = std::move(request);
    }

    std::int32_t Protocol::StartScene(const Request* transition)
    {
        // OSF can emit lifecycle cues synchronously, before StartScene returns
        // the handle that identifies them. OnCue/OnSceneEnd defer those.
        m_deferredSceneEvents.clear();
        m_sceneStartInProgress = true;
        const auto handle = transition ? m_runtime.StartTransition(*transition) : m_runtime.StartHelmetHold();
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
        if (m_helmetHoldSceneHandle) {
            EndHelmetHold(true);
            return true;
        }
        if (m_active || m_pending || m_stable != TargetState::Unsealed || m_desired != TargetState::Unsealed ||
            m_runtime.VisualSealed()) {
            m_runtime.Notify("UNSEAL HELMET FIRST");
            return false;
        }

        m_helmetHoldEntered = false;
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
        if (request.priority == Priority::VeryLow && request.reason != RequestReason::Cosmetic) {
            request.priority = DefaultPriority(request.reason);
        }
        if (request.reason == RequestReason::Manual && request.target == TargetState::Unsealed &&
            IsExposed(m_environment) && m_config.rejectUnsafeUnseal) {
            m_runtime.Notify("EXTERNAL ENVIRONMENT UNSAFE");
            return;
        }

        // An explicit choice and a safety seal are new information: neither
        // waits out a settle earned by an earlier beat.
        if (request.reason == RequestReason::Manual || request.priority == Priority::Critical) ClearCommitment();

        if (request.reason == RequestReason::UnsafeEnvironment || request.reason == RequestReason::AnticipatedExposure) {
            m_manualOverride.reset();
        } else if (request.reason == RequestReason::Manual) {
            m_manualOverride = request.target;
        } else if (m_manualOverride && request.target != *m_manualOverride && request.priority != Priority::Critical) {
            // Ambient policy must not immediately undo an explicit player choice.
            // Safety and ship-exit requests clear the override above.
            return;
        }

        if (request.target == TargetState::Sealed && m_helmetHoldSceneHandle) {
            request.fromHelmetHold = m_helmetHoldEntered;
            EndHelmetHold(!request.fromHelmetHold);
        }

        const bool safetySeal = request.target == TargetState::Sealed && request.priority == Priority::Critical;
        if (!m_active) {
            if (request.target == m_stable) {
                m_desired = request.target;
                m_pending.reset();
            } else {
                Queue(std::move(request));
            }
            return;
        }

        if (request.target == m_active->request.target) {
            if (request.priority >= m_active->request.priority) {
                m_active->request.priority = request.priority;
                m_active->request.reason = request.reason;
                m_active->departureWithdrawn = false;
            }
            m_desired = request.target;
            if (safetySeal) {
                m_pending.reset();
                Abort(true);
            }
            return;
        }
        if (request.priority < m_active->request.priority) return;

        // A second manual press is a countermand, not a request to patiently
        // finish the wrong animation and then play another one. Before the
        // cue-gated commit this restores the starting snapshot. After commit
        // it finalizes the visible result and queues the inverse for the same
        // protocol tick; manual requests bypass the ordinary cooldown.
        if (request.reason == RequestReason::Manual) {
            request.fromHelmetHold = request.target == TargetState::Sealed && m_active->holdingHelmet;
            m_pending.reset();
            Abort(false, request.fromHelmetHold);
            if (request.target == m_stable) m_desired = m_stable;
            else Queue(std::move(request));
            return;
        }

        Queue(std::move(request));
        if (safetySeal) {
            Abort(false);
            m_pending.reset();
            Finish(TargetState::Sealed);
        }
    }

    void Protocol::AbandonAll()
    {
        m_runtime.SetHairFade(1.0F, kHairFadeInSeconds);
        EndHelmetHold(false);
        Abort(false);
        m_manualOverride.reset();
        m_pending.reset();
        ClearCommitment();
    }

    void Protocol::SealForCockpitDeparture()
    {
        AbandonAll();
        Finish(TargetState::Sealed);
    }

    void Protocol::CancelAnticipatedExposure()
    {
        if (m_pending && m_pending->reason == RequestReason::AnticipatedExposure) m_pending.reset();
        // A look-away is not an animation interruption. Aborting here restores
        // the pre-seal snapshot and teleports a carried helmet back to the hip.
        // Keep the current scene/cues intact; the vanilla observer will request
        // ordinary indoor removal once it ends, using the latest environment.
        if (m_active && m_active->request.reason == RequestReason::AnticipatedExposure) {
            m_active->departureWithdrawn = true;
        }
        if (!m_active && !m_pending) m_desired = m_stable;
    }

    bool Protocol::CanStart(const Request& request, const Context& context) const
    {
        if (context.loading) return false;
        if (context.deferral != DeferralReason::None && NeedsCleanWindow(request, context)) return false;
        if (request.target == TargetState::Sealed) {
            return request.priority == Priority::Critical || request.reason == RequestReason::Combat || context.playerStable;
        }
        if (!context.playerStable) return false;
        if (!IsBreathable(m_environment)) {
            // Automatic policy always waits for a confirmed-safe reading. UNKNOWN
            // was never reported unsafe, so an explicit player request wins there;
            // EXPOSED honors the advanced guard.
            return request.reason == RequestReason::Manual && (!IsExposed(m_environment) || !m_config.rejectUnsafeUnseal);
        }
        if (request.reason == RequestReason::AutomaticSafeArea || request.reason == RequestReason::ExternalPolicy) {
            return m_safeSince >= 0.0 && context.nowSeconds - m_safeSince >= m_config.safeDwellSeconds &&
                !context.automaticUnsealHeld;
        }
        return true;
    }

    bool Protocol::NeedsCleanWindow(const Request& request, const Context& context) const
    {
        // Only automatic motion waits for a clean window. An instant swap, or a
        // request that will resolve instantly anyway, has nothing to look bad.
        return IsAutomaticRequest(request) && context.animationAvailable &&
            ResolveStyle(request, context) != AnimationStyle::Instant;
    }

    bool Protocol::AutomaticFallbackDue(const Request& request, const Context& context) const
    {
        if (!IsAutomaticRequest(request)) return false;
        // The fallback performs vanilla's swap; it never unseals somewhere the
        // classifier has not confirmed breathable.
        if (request.target == TargetState::Unsealed) {
            if (!IsBreathable(m_environment)) return false;
            // A follower may still be catching up or using furniture after boarding.
            // Keep the helmet worn through the blocker and the subsequent safe dwell.
            if (m_actor == Actor::Companion && NeedsCleanWindow(request, context) &&
                !IsPermanentDeferral(context.deferral)) return false;
        }
        return IsPermanentDeferral(context.deferral) ||
            (m_pendingSince >= 0.0 && context.nowSeconds - m_pendingSince >= m_config.deferralTimeoutSeconds);
    }

    void Protocol::FallBackToInstant(TargetState target)
    {
        // Silent by design: the player sees exactly the vanilla instant swap.
        // A swap earns no commitment: the player never saw a beat to undo.
        ++m_automaticFallbacks;
        Finish(target);
    }

    void Protocol::Commit(const Request& request)
    {
        // Critical seals are already held in place by the environment itself,
        // and a manual choice is held by m_manualOverride.
        if (request.priority == Priority::Critical) return;
        m_committedState = request.target;
        m_committedUntil = m_lastTickAt + m_config.commitmentSeconds;
    }

    bool Protocol::CommitmentHolds(const Request& request, const Context& context) const
    {
        // Read the live config, not the stored deadline, so lowering the
        // setting to zero releases a window that is already running.
        return m_config.commitmentSeconds > 0.0 && IsAutomaticRequest(request) &&
            request.target != m_committedState && context.nowSeconds < m_committedUntil;
    }

    AnimationStyle Protocol::ResolveStyle(const Request& request, const Context& context) const
    {
        if (request.style == AnimationStyle::Instant) return AnimationStyle::Instant;
        if (request.style != AnimationStyle::Adaptive) return AnimationStyle::Full;
        const bool urgentSeal = request.target == TargetState::Sealed &&
            (request.priority == Priority::Critical || (request.reason == RequestReason::Combat && context.inCombat));
        return urgentSeal ? AnimationStyle::Instant : AnimationStyle::Full;
    }

    void Protocol::Tick(const Context& context)
    {
        m_lastTickAt = context.nowSeconds;
        SetEnvironment(context.environment);

        if (context.loading) {
            m_runtime.SetHairFade(1.0F, 0.0F);
            EndHelmetHold(false);
            m_manualOverride.reset();
            m_pending.reset();
            if (m_active) Interrupt(InterruptReason::Loading, false);
            m_desired = m_stable;
            m_runtime.SetStowedHelmetVisible(false);
            m_phase = Phase::Reconciling;
            return;
        }

        if (m_phase == Phase::Reconciling) {
            // Save loads adopt their world's gear via Reconcile before Tick.
            // A door fade resumes the committed state, even if the destination
            // makes the same decision. Keep any request from the arrival frame.
            m_phase = StablePhase(m_stable);
            m_runtime.SetStowedHelmetVisible(!IsSealed(m_stable) && !m_helmetHoldEntered);
        }

        if (!IsBreathable(m_environment) || !context.playerStable) m_safeSince = -1.0;
        else if (m_safeSince < 0.0) m_safeSince = context.nowSeconds;

        if (m_dialogueSceneHandle && !context.dialogue) {
            const auto handle = std::exchange(m_dialogueSceneHandle, 0);
            // Restore only a pause we still own. An externally changed speed
            // belongs to its writer. Failure settles instead of leaving a prop
            // permanently frozen in hand.
            const auto speed = m_runtime.SceneSpeed(handle);
            if (!context.playerStable || !context.animationAvailable || !std::isfinite(speed) || speed < 0.0F ||
                (speed == 0.0F && !m_runtime.SetSceneSpeed(handle, m_dialogueResumeSpeed))) {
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

        const bool manual = request.reason == RequestReason::Manual;
        if (request.target == TargetState::Unsealed && IsExposed(m_environment) && (!manual || m_config.rejectUnsafeUnseal)) {
            if (manual) {
                m_runtime.Notify("EXTERNAL ENVIRONMENT UNSAFE");
                m_manualOverride.reset();
            }
            m_pending.reset();
            m_desired = m_stable;
            return;
        }

        if (IsAutomaticRequest(request) && context.deferral == DeferralReason::Loading) {
            // A door fade can keep the old cell/policy alive beyond the timeout.
            // Keep the committed presentation until the destination is usable;
            // neither motion nor an instant fallback may consume that old policy.
            m_pendingSince = -1.0;
            m_safeSince = -1.0;
            return;
        }

        if (IsBreathable(m_environment) && NeedsCleanWindow(request, context) &&
            context.nowSeconds < context.automaticTransitionAfter) {
            // Presentation spacing is not time spent waiting on an actor blocker.
            m_pendingSince = -1.0;
            return;
        }

        if (CommitmentHolds(request, context)) {
            // A settle is not time spent waiting on an actor blocker. Pausing
            // the clock keeps the deferral timeout from snapping the helmet
            // instantly partway through the window.
            m_pendingSince = -1.0;
            return;
        }

        if (m_pendingSince < 0.0) m_pendingSince = context.nowSeconds;
        if (!CanStart(request, context)) {
            if (AutomaticFallbackDue(request, context)) {
                m_pending.reset();
                FallBackToInstant(request.target);
            }
            return;
        }

        const bool coolingDown = context.nowSeconds - m_lastFinishAt < m_config.transitionCooldownSeconds;
        const bool responsive = manual || request.reason == RequestReason::AnticipatedExposure ||
            request.reason == RequestReason::Combat;
        if (coolingDown && request.priority != Priority::Critical && !responsive) return;

        m_pending.reset();
        Start(request, context);
    }

    void Protocol::Start(const Request& request, const Context& context)
    {
        Request resolved = request;
        resolved.style = ResolveStyle(request, context);
        const bool sealing = request.target == TargetState::Sealed;

        // A missing runtime must not hide the real helmet without a handoff.
        // Explicit instant mode is deliberate; sealing still has a safe fallback.
        if (!context.animationAvailable && !sealing && resolved.style != AnimationStyle::Instant) {
            if (IsAutomaticRequest(request)) {
                // Automatic motion that cannot animate is vanilla's instant swap.
                FallBackToInstant(request.target);
                return;
            }
            m_desired = m_stable;
            m_manualOverride.reset();
            m_runtime.Notify("HELMET ANIMATION UNAVAILABLE");
            return;
        }

        const bool urgentSeal = sealing && (request.priority == Priority::Critical || !context.playerStable);
        if (resolved.style == AnimationStyle::Instant || !context.animationAvailable || urgentSeal) {
            Finish(request.target);
            return;
        }

        const Snapshot snapshot{ .stable = m_stable, .visualSealed = m_runtime.VisualSealed() };
        const auto handle = StartScene(&resolved);
        if (!handle) {
            if (sealing) {
                Finish(TargetState::Sealed);
            } else if (IsAutomaticRequest(request)) {
                // Nothing was hidden before the start failed; perform vanilla's
                // decision as its instant swap instead of disagreeing with it.
                FallBackToInstant(TargetState::Unsealed);
            } else {
                Restore(snapshot);
                m_manualOverride.reset();
                m_runtime.Notify("HELMET ANIMATION FAILED");
            }
            return;
        }

        m_phase = sealing ? Phase::Sealing : Phase::Unsealing;
        m_active = Transition{ .request = std::move(resolved), .snapshot = snapshot, .sceneHandle = handle };
        ReplayDeferredSceneEvents(handle);
    }

    void Protocol::OnCue(std::int32_t sceneHandle, std::string_view cue)
    {
        if (m_sceneStartInProgress) {
            m_deferredSceneEvents.push_back({ .sceneHandle = sceneHandle, .cue = std::string(cue) });
            return;
        }
        const bool hold = m_helmetHoldSceneHandle && m_helmetHoldSceneHandle == sceneHandle;
        if (!hold && (!m_active || m_active->sceneHandle != sceneHandle)) return;

        // Cues shared by the hold pose and transitions.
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
        // A queued stage-exit cue may arrive after the dialogue pause request.
        // Never preserve a pose once it has left the authored held window.
        if (m_dialogueSceneHandle == sceneHandle && !holding) {
            Interrupt(InterruptReason::ExternalScene);
            return;
        }
        // The hold pose never owns the worn helmet or scalp hair.
        if (hold) return;

        if (cue == "suitprotocol.hair.fade_out") {
            m_runtime.SetHairFade(0.0F, kHairFadeOutSeconds);
        } else if (cue == "suitprotocol.hair.fade_hidden") {
            // Hair is under the worn helmet: hide it before the helmet is removed.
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
        m_lastFinishAt = m_lastTickAt;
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
        ForgetDialogueHold(sceneHandle);
        if (m_helmetHoldSceneHandle && m_helmetHoldSceneHandle == sceneHandle) {
            m_helmetHoldSceneHandle = 0;
            m_helmetHoldEntered = false;
            if (m_stable == TargetState::Unsealed && m_desired == TargetState::Unsealed) m_runtime.SetStowedHelmetVisible(true);
            return;
        }
        if (!m_active || m_active->sceneHandle != sceneHandle) return;

        const auto finished = *std::exchange(m_active, std::nullopt);
        const auto target = finished.request.target;
        if (finished.committed || (runtimeSucceeded && IsSealed(target))) {
            // Only the cue proves the helmet visibly moved. A seal whose scene
            // ended without one is finished for bookkeeping, not on screen.
            if (finished.committed) Commit(finished.request);
            Finish(target);
        } else if (IsAutomaticRequest(finished.request) &&
            (!finished.departureWithdrawn || IsExposed(m_environment)) &&
            (IsSealed(target) || IsBreathable(m_environment))) {
            // A failed automatic scene never leaves a half state: Finish writes
            // the complete vanilla result, as the instant swap would have. A
            // withdrawn prediction is no longer that decision; without actual
            // exposure, restore its snapshot if the motion never committed.
            FallBackToInstant(target);
        } else {
            Restore(finished.snapshot);
        }
    }

    void Protocol::Abort(bool forceDesired, bool preserveHelmetHandoff)
    {
        if (!m_active) return;
        const auto interrupted = *std::exchange(m_active, std::nullopt);
        ForgetDialogueHold(interrupted.sceneHandle);
        m_runtime.StopTransition(interrupted.sceneHandle);

        const auto& request = interrupted.request;
        const bool safetySeal = IsSealed(request.target) && request.priority == Priority::Critical;
        // forceDesired finishes a transition that may never have reached its
        // commit cue, so it earns no settle even though it writes the state.
        if (interrupted.committed) Commit(request);
        if (interrupted.committed || forceDesired || safetySeal) Finish(request.target, !preserveHelmetHandoff);
        else Restore(interrupted.snapshot);
    }

    void Protocol::EndHelmetHold(bool restoreStow)
    {
        if (!m_helmetHoldSceneHandle) return;
        const auto handle = std::exchange(m_helmetHoldSceneHandle, 0);
        ForgetDialogueHold(handle);
        m_helmetHoldEntered = false;
        if (restoreStow && m_stable == TargetState::Unsealed) m_runtime.SetStowedHelmetVisible(true);
        m_runtime.StopTransition(handle);
    }

    void Protocol::Interrupt(InterruptReason reason, bool forceDesired)
    {
        if (reason == InterruptReason::Dialogue && !forceDesired && HoldForDialogue()) return;
        m_runtime.SetHairFade(1.0F, kHairFadeInSeconds);
        EndHelmetHold(true);
        // Transient blockers retry the same motion; world and equipment changes do not.
        const bool transient = reason != InterruptReason::Loading && reason != InterruptReason::CellChanged &&
            reason != InterruptReason::EquipmentChanged;
        std::optional<Request> retry;
        if (transient && !forceDesired && m_active && !m_active->committed && !m_active->holdingHelmet &&
            !m_active->departureWithdrawn) {
            retry = m_active->request;
            retry->fromHelmetHold = false;
        }
        Abort(forceDesired);
        if (retry) Queue(std::move(*retry));
    }

    bool Protocol::HoldForDialogue()
    {
        if (!IsBreathable(m_environment) || m_runtime.VisualSealed()) return false;
        const auto handle = m_active && m_active->committed && m_active->holdingHelmet &&
            m_active->request.target == TargetState::Unsealed ? m_active->sceneHandle :
            (m_helmetHoldEntered ? m_helmetHoldSceneHandle : 0);
        if (!handle) return false;
        if (m_dialogueSceneHandle == handle) return true;
        const auto speed = m_runtime.SceneSpeed(handle);
        if (!std::isfinite(speed) || speed <= 0.0F || !m_runtime.SetSceneSpeed(handle, 0.0F)) return false;
        m_dialogueSceneHandle = handle;
        m_dialogueResumeSpeed = speed;
        return true;
    }

    void Protocol::ForgetDialogueHold(std::int32_t handle)
    {
        if (m_dialogueSceneHandle == handle) m_dialogueSceneHandle = 0;
    }

    void Protocol::ResetForLoad()
    {
        m_active.reset();
        m_pending.reset();
        m_manualOverride.reset();
        m_helmetHoldSceneHandle = 0;
        m_helmetHoldEntered = false;
        m_deferredSceneEvents.clear();
        m_sceneStartInProgress = false;
        m_dialogueSceneHandle = 0;
        m_environment = EnvironmentClass::Unknown;
        m_safeSince = -1.0;
        m_pendingSince = -1.0;
        m_lastFinishAt = -std::numeric_limits<double>::infinity();
        ClearCommitment();
        m_phase = Phase::Reconciling;
    }

    void Protocol::Reconcile(std::optional<TargetState> forcedState)
    {
        // Adopting an observed state is a fresh baseline, not a performed beat.
        AbandonAll();

        const auto resolved = forcedState.value_or(TargetFor(m_runtime.VisualSealed()));
        m_runtime.SetVisualSealed(IsSealed(resolved));
        m_runtime.SetStowedHelmetVisible(!IsSealed(resolved));
        m_stable = m_desired = resolved;
        m_phase = StablePhase(resolved);
    }

    void Protocol::SetEnvironment(EnvironmentClass environment)
    {
        if (m_environment == environment) return;
        m_environment = environment;
        m_safeSince = -1.0;
        // A new classification is new information. This is what lets a real
        // door transit seal at once instead of waiting out the indoor settle.
        ClearCommitment();
        if (!IsExposed(environment) && environment != EnvironmentClass::Unknown) return;

        EndHelmetHold(true);
        if (IsExposed(environment)) {
            m_manualOverride.reset();
        } else if (m_pending && m_pending->target == TargetState::Unsealed) {
            // Transitional state retains the last stable presentation. A cosmetic
            // request from the previous cell must not survive into the next one.
            if (m_pending->reason == RequestReason::Manual) m_manualOverride.reset();
            m_pending.reset();
            m_desired = m_stable;
        }
        if (m_active && m_active->request.target == TargetState::Unsealed) {
            if (m_active->request.reason == RequestReason::Manual) m_manualOverride.reset();
            Abort(false);
        }
    }

    Status Protocol::GetStatus() const
    {
        Status status{
            .phase = m_phase,
            .stable = m_stable,
            .desired = m_desired,
            .helmetHoldSceneHandle = m_helmetHoldSceneHandle,
            .holdingHelmet = m_helmetHoldEntered,
            .pending = m_pending,
            .manualOverride = m_manualOverride,
            .automaticFallbacks = m_automaticFallbacks,
            .dialogueHeld = m_dialogueSceneHandle != 0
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
