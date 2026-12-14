#pragma once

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

        struct HelmetHoldState
        {
            std::int32_t sceneHandle{};
            HelmetCarrier carrier{ HelmetCarrier::Hip };
            bool entered{};
            bool releasing{};

            void Reset() noexcept { *this = {}; }
        };

        struct Transition
        {
            Request request;
            Snapshot snapshot;
            std::int32_t sceneHandle{};
            HelmetCarrier carrier{ HelmetCarrier::Hip };
            bool committed{};
            bool holdingHelmet{};
            bool commitLocked{};
            bool perspectiveSwitchDeclined{};
            float preBoostSpeed{ 1.0F };
            std::optional<Request> bufferedReverse;
        };

        struct InFlightReplacement
        {
            enum class Kind : std::uint8_t
            {
                ActiveRedirect,
                PromoteHoldToSeal,
                HoldRelease,
                PerspectiveSwitch
            };

            Kind kind{ Kind::ActiveRedirect };
            std::int32_t handle{};
            RedirectKind redirectKind{ RedirectKind::RaiseFromHand };
            Request targetRequest{};
            bool urgent{};
            bool toFirstPerson{};
            TargetState prevStable{ TargetState::Sealed };
            Phase prevPhase{ Phase::Sealed };
            std::optional<Transition> prevActive;
            HelmetHoldState prevHold{};
        };

        struct DeferredSceneEvent
        {
            std::int32_t sceneHandle{};
            std::string cue;
            bool nodeTransition{};
            bool sceneEnd{};
            bool runtimeSucceeded{};
        };

        template <class Fn>
        auto CallWithDeferredEvents(Fn&& fn) -> decltype(fn());
        bool HasInFlightReplacement(std::int32_t handle = 0) const noexcept;
        void CommitInFlightReplacement(std::int32_t handle);
        void HandleFailedReplacement();
        void Start(const Request& request, const Context& context);
        std::int32_t StartScene(const Request* transition); // Null starts the helmet hold.
        void ReplayDeferredSceneEvents(std::int32_t sceneHandle);
        bool PromoteHelmetHoldToSeal(Request request, bool urgent);
        bool TryRedirectActive(RedirectKind kind, Request request, bool urgent);
        void QueuePending(Request request);
        void BufferReverse(Request request, bool boostSeatingSpeed);
        void ClearBufferedReverse();
        std::optional<Request> ManualRecoveryIntent() const;
        void FlushBufferedReverse();
        void Settle(TargetState stable, bool visualSealed, bool showStow);
        void Finish(TargetState target, bool restoreStow = true);
        void Restore(const Snapshot& snapshot, bool notifyUnsealAborted = false);
        void Abort(bool forceDesired, bool preserveHelmetHandoff = false, bool notifyHeadlampRollback = true);
        void SettleInterrupted(const Transition& interrupted, bool forceDesired = false,
            bool preserveHelmetHandoff = false, bool notifyHeadlampRollback = true);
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
        HelmetHoldState m_helmetHold{};
        std::optional<InFlightReplacement> m_inFlightReplacement;
        std::vector<DeferredSceneEvent> m_deferredSceneEvents;
        bool m_sceneStartInProgress{};
        std::int32_t m_pausedSceneHandle{};
        float m_pausedResumeSpeed{ 1.0F };
        bool m_dialoguePaused{};
        bool m_photoModePaused{};
    };
}
