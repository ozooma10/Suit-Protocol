#pragma once

#include "Core/PacingPolicy.h"
#include "Core/Runtime.h"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace SuitProtocol
{
    // Pure helmet animation & presentation state machine.
    // Owns scene execution, cue-gated commits, hair fades, hip stow handoffs,
    // held-helmet pauses (dialogue & photo mode), carry toggle, and manual countermand.
    // Automatic-mode policy lives separately in AutoPolicy.
    class Protocol
    {
    public:
        explicit Protocol(IRuntime& runtime) : m_runtime(runtime) {}

        void Submit(Request request);
        // Immediate non-animated state change (used for area-arrival vacuum seals,
        // non-carriable helmets, and busy-seal fallback).
        void Snap(TargetState target);
        // Cancels any pending or active removal (e.g. when stepping into unsafe air).
        void AbortUnseal();
        bool ToggleHelmetHold();

        void Tick(const Context& context);
        void OnCue(std::int32_t sceneHandle, std::string_view cue);
        void OnNodeTransition(std::int32_t sceneHandle);
        void OnSceneEnd(std::int32_t sceneHandle, bool runtimeSucceeded);
        // Attempts an in-place 1P <-> 3P perspective handoff on an uncommitted active transition.
        bool TrySwitchPerspective(bool toFirstPerson);
        void Interrupt(InterruptReason reason, bool forceDesired = false);
        void Reconcile(std::optional<TargetState> forcedState = std::nullopt);
        // World replacement invalidates scene handles; never stop or restore the outgoing world.
        void ResetForLoad();

        Status GetStatus() const;

    private:
        struct Snapshot
        {
            TargetState stable{ TargetState::Sealed };
            bool visualSealed{ true };
        };

        struct Transition
        {
            Request request;
            Snapshot snapshot;
            std::int32_t sceneHandle{};
            HelmetCarrier carrier{ HelmetCarrier::Hip };
            bool committed{};
            bool detachedFromHead{};
            bool holdingHelmet{};
            bool commitLocked{};
            bool redirectInFlight{};
            bool dwellAdvancing{};
            bool autoAdvanceSuppressed{};
            float preBoostSpeed{ 1.0F };
            SmartCarryDwell dwell;
            std::optional<Request> bufferedReverse;
        };

        struct DeferredSceneEvent
        {
            std::int32_t sceneHandle{};
            std::string cue;
            bool nodeTransition{};
            bool sceneEnd{};
            bool runtimeSucceeded{};
        };

        void Start(const Request& request, const Context& context);
        std::int32_t StartScene(const Request* transition); // Null starts the helmet hold.
        void ReplayDeferredSceneEvents(std::int32_t sceneHandle);
        bool PromoteHelmetHoldToSeal(Request request, bool urgent);
        bool TryRedirectActive(RedirectKind kind, Request request, bool urgent);
        void FlushBufferedReverse();
        void Settle(TargetState stable, bool visualSealed, bool showStow);
        void Finish(TargetState target, bool restoreStow = true);
        void Restore(const Snapshot& snapshot, bool notifyUnsealAborted = false);
        void Abort(bool forceDesired, bool preserveHelmetHandoff = false, bool notifyHeadlampRollback = true);
        void AbandonAll(bool notifyHeadlampRollback = true);
        void EndHelmetHold(bool restoreStow);
        bool PauseScene(std::int32_t handle);
        bool HoldForDialogue();
        bool HoldForPhotoMode();
        void ForgetPausedScene(std::int32_t handle);

        IRuntime& m_runtime;
        Phase m_phase{ Phase::Reconciling };
        TargetState m_stable{ TargetState::Sealed };
        TargetState m_desired{ TargetState::Sealed };
        std::optional<Request> m_pending;
        std::optional<Transition> m_active;
        std::int32_t m_helmetHoldSceneHandle{};
        HelmetCarrier m_helmetHoldCarrier{ HelmetCarrier::Hip };
        bool m_helmetHoldEntered{};
        bool m_helmetHoldReleasing{};
        bool m_helmetHoldRedirectInFlight{};
        std::vector<DeferredSceneEvent> m_deferredSceneEvents;
        bool m_sceneStartInProgress{};
        std::int32_t m_pausedSceneHandle{};
        float m_pausedResumeSpeed{ 1.0F };
        bool m_dialoguePaused{};
        bool m_photoModePaused{};
    };
}
