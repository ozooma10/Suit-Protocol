#pragma once

#include "Core/Runtime.h"

#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace SuitProtocol
{
    class Protocol
    {
    public:
        enum class Actor { Player, Companion };
        explicit Protocol(IRuntime& runtime, ProtocolConfig config = {}, Actor actor = Actor::Player);

        void Submit(Request request);
        // Withdraw queued departure work; let started motion finish without a snap.
        void CancelAnticipatedExposure();
        // Frame-drain only, after a confirmed cockpit departure. No seated
        // animation or waiting for the fade/furniture deferral timeout.
        void SealForCockpitDeparture();
        bool ToggleHelmetHold();
        void Tick(const Context& context);
        void OnCue(std::int32_t sceneHandle, std::string_view cue);
        void OnSceneEnd(std::int32_t sceneHandle, bool runtimeSucceeded);
        void Interrupt(InterruptReason reason, bool forceDesired = false);
        void Reconcile(std::optional<TargetState> forcedState = std::nullopt);
        // World replacement invalidates scene handles; never stop or restore the outgoing world.
        void ResetForLoad();
        void SetEnvironment(EnvironmentClass environment);
        // A new vanilla presentation decision supersedes an earlier manual choice.
        void ClearManualOverride() { m_manualOverride.reset(); }

        Status GetStatus() const;
        // A request for the stable state withdraws the pending request, except
        // a stronger seal that confirmed exposure still demands. Submit refuses
        // the request then; callers may check first instead of resubmitting.
        bool KeepsPendingSeal(const Request& request) const;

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
            bool committed{};
            bool holdingHelmet{};
            // Finish a withdrawn departure's current motion, but never retry it
            // after an interruption unless a new request renews the intent.
            bool departureWithdrawn{};
        };

        struct DeferredSceneEvent
        {
            std::int32_t sceneHandle{};
            std::string cue;
            bool sceneEnd{};
            bool runtimeSucceeded{};
        };

        bool CanStart(const Request& request, const Context& context) const;
        bool NeedsCleanWindow(const Request& request, const Context& context) const;
        // A beat that reached its commit cue settles before an automatic
        // request may reverse it. The cue is the only evidence that the helmet
        // visibly changed hands, so a forced or instant finish earns nothing.
        void Commit(const Request& request);
        bool CommitmentHolds(const Request& request, const Context& context) const;
        void ClearCommitment() noexcept { m_committedUntil = -std::numeric_limits<double>::infinity(); }
        bool AutomaticFallbackDue(const Request& request, const Context& context) const;
        void Queue(Request request);
        void Start(const Request& request, const Context& context);
        std::int32_t StartScene(const Request* transition); // Null starts the helmet hold.
        void ReplayDeferredSceneEvents(std::int32_t sceneHandle);
        void FallBackToInstant(TargetState target);
        void Settle(TargetState stable, bool visualSealed, bool showStow);
        void Finish(TargetState target, bool restoreStow = true);
        void Restore(const Snapshot& snapshot);
        void Abort(bool forceDesired, bool preserveHelmetHandoff = false);
        void AbandonAll();
        void EndHelmetHold(bool restoreStow);
        bool HoldForDialogue();
        void ForgetDialogueHold(std::int32_t handle);

        IRuntime& m_runtime;
        ProtocolConfig m_config;
        Actor m_actor;
        Phase m_phase{ Phase::Reconciling };
        TargetState m_stable{ TargetState::Sealed };
        TargetState m_desired{ TargetState::Sealed };
        std::optional<Request> m_pending;
        std::optional<Transition> m_active;
        std::int32_t m_helmetHoldSceneHandle{};
        bool m_helmetHoldEntered{};
        double m_safeSince{ -1.0 };
        double m_lastFinishAt{ -std::numeric_limits<double>::infinity() };
        double m_lastTickAt{};
        // When the current pending target was first seen by Tick; negative
        // until then, so a request queued before the first tick is not stale.
        double m_pendingSince{ -1.0 };
        std::uint32_t m_automaticFallbacks{};
        TargetState m_committedState{ TargetState::Sealed };
        double m_committedUntil{ -std::numeric_limits<double>::infinity() };
        EnvironmentClass m_environment{ EnvironmentClass::Unknown };
        std::optional<TargetState> m_manualOverride;
        std::vector<DeferredSceneEvent> m_deferredSceneEvents;
        bool m_sceneStartInProgress{};
        std::int32_t m_dialogueSceneHandle{};
        float m_dialogueResumeSpeed{ 1.0F };
    };
}
