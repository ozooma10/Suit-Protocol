#pragma once

#include "Config.h"
#include "Core/DoorTransit.h"
#include "Core/DepartureIntent.h"
#include "Core/AirlockCycle.h"
#include "Core/CockpitDeparture.h"
#include "Core/EnvironmentClassifier.h"
#include "Core/EnvironmentEvidenceTracker.h"
#include "Core/FollowerDiscovery.h"
#include "Core/MotionDeferralTracker.h"
#include "Core/PlayerActivityTracker.h"
#include "Core/Protocol.h"
#include "Core/VanillaPresentation.h"
#include "Integration/StarfieldRuntime.h"
#include "Integration/CompanionSession.h"

#ifdef SUIT_PROTOCOL_TEST_HOOKS
#include "Integration/RuntimeServiceTestHooks.h"
#endif

#include <atomic>
#include <mutex>
#include <variant>
#include <vector>

namespace SuitProtocol
{
    // Owns the protocol and runs it once per engine frame. Producers on any
    // thread enqueue commands; all engine work happens in Tick.
    class RuntimeService final :
        public RE::BSTEventSink<RE::TESLoadGameEvent>,
        public RE::BSTEventSink<RE::TESEquipEvent>,
        public RE::BSTEventSink<RE::TESActorActivatedRefEvent>,
        public RE::BSTEventSink<RE::TakeoffMenu_ExitShip>
    {
    public:
        enum class Action : std::uint8_t
        {
            Toggle,
            HelmetHold,
            ProxyStow,
            ProxyClear,
            HelmetDiagnostics,
            ProtocolDiagnostics,
            PerfDiagnostics,
            CompanionDiagnostics
        };

        enum class CompanionAction : std::uint8_t { Bind, Request, Release };

        static RuntimeService& Get();

        void SetGameVersionVerified(bool verified) { m_gameVersionVerified = verified; }
        bool Initialize();
        void Tick();

        void QueueRequest(Request request) { Enqueue(std::move(request)); }
        void QueueAction(Action action) { Enqueue(action); }
        void QueueEnvironment(EnvironmentClass environment);
        void QueueInterrupt(InterruptReason reason, bool forceDesired) { Enqueue(InterruptCommand{ reason, forceDesired }); }
        void QueueReconcile() { Enqueue(ReconcileCommand{ ReconcileOrigin::Forced }); }
        void QueueApplySettings(LiveSettings settings);
        void QueueCompanion(CompanionAction action, std::uint32_t actor, bool sealed = true);
        void QueueFollowerReport(std::int32_t token, std::uint32_t actor, FollowerState state)
        { Enqueue(FollowerReport{ token, actor, state }); }
        void QueueDepartureReport(std::int32_t token, std::uint32_t cell, std::uint32_t door, bool accessible)
        { Enqueue(DepartureReport{ token, cell, door, accessible }); }
        void QueueAirlockReport(std::int32_t token, std::uint32_t cell, AirlockSnapshot sample)
        { Enqueue(AirlockReport{ token, cell, sample }); }
        Status GetStatus() const;
#ifdef SUIT_PROTOCOL_TEST_HOOKS
        void QueueCockpitTest(int action);
        void QueueFollowerDelayTest(float seconds);
        void QueueCleanupDelayTest(float seconds);
        void QueueDepartureRaceTest(int action);
        void QueueApproachTest(float x0, float y0, float x1, float y1, float z, float seconds);

#endif

        RE::BSEventNotifyControl ProcessEvent(const RE::TakeoffMenu_ExitShip&, RE::BSTEventSource<RE::TakeoffMenu_ExitShip>*) override;

        RE::BSEventNotifyControl ProcessEvent(const RE::TESLoadGameEvent&, RE::BSTEventSource<RE::TESLoadGameEvent>*) override;
        RE::BSEventNotifyControl ProcessEvent(const RE::TESEquipEvent& event, RE::BSTEventSource<RE::TESEquipEvent>*) override;
        RE::BSEventNotifyControl ProcessEvent(const RE::TESActorActivatedRefEvent& event, RE::BSTEventSource<RE::TESActorActivatedRefEvent>*) override;

    private:
        enum class ReconcileOrigin : std::uint8_t { Forced, Load };
        struct EnvironmentCommand { EnvironmentClass environment; std::uint64_t generation; };
        struct InterruptCommand { InterruptReason reason; bool forceDesired; };
        struct ApplySettingsCommand { LiveSettings settings; };
        struct EquipmentCommand { std::uint32_t actorID; std::uint32_t formID; bool equipped; };
        struct CompanionCommand { CompanionAction action; std::uint32_t actorID; bool sealed; };
        struct FollowerReport { std::int32_t token; std::uint32_t actorID; FollowerState state; };
        struct ActivationCommand { std::uint32_t formID; };
        struct CockpitExitCommand { CockpitDeparture sample; double receivedAt; };
#ifdef SUIT_PROTOCOL_TEST_HOOKS
        using CockpitTestCommand = RuntimeServiceTestHooks::CockpitTestCommand;
        using FollowerDelayTestCommand = RuntimeServiceTestHooks::FollowerDelayTestCommand;
        using CleanupDelayTestCommand = RuntimeServiceTestHooks::CleanupDelayTestCommand;
        using DepartureRaceTestCommand = RuntimeServiceTestHooks::DepartureRaceTestCommand;
        using ApproachTestCommand = RuntimeServiceTestHooks::ApproachTestCommand;
#endif
        struct DepartureReport { std::int32_t token; std::uint32_t cell, door; bool accessible; };
        struct AirlockReport { std::int32_t token; std::uint32_t cell; AirlockSnapshot sample; };
        struct ReconcileCommand { ReconcileOrigin origin; };
        using Command = std::variant<Request, EnvironmentCommand, InterruptCommand, ApplySettingsCommand, EquipmentCommand,
            ActivationCommand, DepartureReport, AirlockReport, ReconcileCommand, CompanionCommand, FollowerReport,
#ifdef SUIT_PROTOCOL_TEST_HOOKS
            CockpitTestCommand, FollowerDelayTestCommand, CleanupDelayTestCommand, ApproachTestCommand, DepartureRaceTestCommand,
#endif
            CockpitExitCommand, Action>;
        struct CommandEnvelope
        {
            Command command;
            std::uint64_t epoch{};
        };
        struct FrameSample
        {
            bool loading{ true };
            std::optional<EnvironmentProbe> probe;
            bool identityChanged{};
        };

        RuntimeService() = default;
        bool InitializeOnFrame();
        void Enqueue(Command command);

        FrameSample SampleFrame();
        void TrackLifecycle(bool loading);
        void ResetWorld();
        struct CommandContext { bool loading; double nowSeconds; };
        static bool AcceptCommand(const Command& command, bool current);
        void DrainCommands(bool loading, std::uint64_t epoch);
        void Handle(Request& value, const CommandContext& context);
        void Handle(InterruptCommand& value, const CommandContext& context);
        void Handle(EquipmentCommand& value, const CommandContext& context);
        void Handle(CompanionCommand& value, const CommandContext& context);
        void Handle(FollowerReport& value, const CommandContext& context);
        void Handle(ActivationCommand& value, const CommandContext& context);
        void Handle(CockpitExitCommand& value, const CommandContext& context);
#ifdef SUIT_PROTOCOL_TEST_HOOKS
        void Handle(FollowerDelayTestCommand& value, const CommandContext& context);
        void Handle(CleanupDelayTestCommand& value, const CommandContext& context);
        void Handle(DepartureRaceTestCommand& value, const CommandContext& context);
        void Handle(ApproachTestCommand& value, const CommandContext& context);
        void Handle(CockpitTestCommand& value, const CommandContext& context);
#endif
        void Handle(DepartureReport& value, const CommandContext& context);
        void Handle(AirlockReport& value, const CommandContext& context);
        void Handle(EnvironmentCommand& value, const CommandContext& context);
        void Handle(ApplySettingsCommand& value, const CommandContext& context);
        void Handle(ReconcileCommand& value, const CommandContext& context);
        void Handle(Action& value, const CommandContext& context);
        void Execute(Action action);
        void HandleEquipmentChange(const EquipmentCommand& command);
        void HandleActivation(const ActivationCommand& command, double nowSeconds);
        void ObserveDeparture(double nowSeconds, bool loading);
        void ObserveCockpit(double nowSeconds, bool loading);
        void UpdateDeparture(double nowSeconds);
        void QueryAirlock(const AirlockCycle::Query& query);
        // A nominated exit and the player's current range to it; door 0 means none.
        struct DepartureSighting { std::uint32_t door{}; float metres{}; std::array<float, 3> toDoor{}; };
        DepartureSighting DepartureTarget() const;
        void HandleCompanion(const CompanionCommand& command);
        void BindCompanion(std::uint32_t actor, bool restoring, bool automatic = false);
        void PollFollower(double nowSeconds);
        void TickCompanion(double nowSeconds, bool loading, bool animationAvailable);
        void ExecuteReconciliation(ReconcileOrigin origin);
        void UpdatePlayerActivity(RE::PlayerCharacter* player, double nowSeconds);
        void ObserveVanillaPresentation(const Status& status);
        void ForgetVanillaDecision();
        DeferralReason ReadAutomaticDeferral(std::optional<InterruptReason> blocker, double nowSeconds);
        void LogDeferral(DeferralReason deferral, bool pending);

        void ApplyEnvironmentClassification(const EnvironmentClassification& classification);
        void ReclassifyEnvironment() { ApplyEnvironmentClassification(m_evidence.Classify()); }
        void UpdateEnvironmentProbe(const EnvironmentProbe& probe, bool identityChanged);
        void ResetEnvironmentEvidence();

        static void OnSceneEvent(const OSF::API::OSFSceneEvent* event, void* context);
        void LogProtocolDiagnostics();
        void LogPerfDiagnostics();

        bool m_gameVersionVerified{};
        bool m_tickInstalled{};
        bool m_initialized{};
        bool m_initFailed{};
        std::uint64_t m_engineEventToken{};
        std::uint64_t m_sceneEventToken{};

        // Producer side.
        std::mutex m_commandLock;
        std::vector<CommandEnvelope> m_commands;
        CockpitDeparture m_cockpitSample; // Protected by m_commandLock, including callback reads.
        std::uint64_t m_cockpitSampleEpoch{};
        std::atomic<std::uint64_t> m_commandEpoch{ 1 };
        std::atomic_bool m_environmentReportsAccepted{ true };
        std::atomic_bool m_worldResetPending{};
        std::atomic_uint32_t m_companionActorID{};
        std::atomic_uint32_t m_followerActorID{};

        // Frame-drain side. Recursive: scene callbacks re-enter during scene start/stop.
        mutable std::recursive_mutex m_protocolLock;
        Settings m_settings;
        std::unique_ptr<StarfieldRuntime> m_runtime;
        std::unique_ptr<Protocol> m_protocol;
        std::unique_ptr<CompanionSession> m_companion;
        std::uint16_t m_companionLookupCountdown{};
        FollowerDiscovery m_followers;
#ifdef SUIT_PROTOCOL_TEST_HOOKS
        using ApproachTestPath = RuntimeServiceTestHooks::ApproachTestPath;
        RuntimeServiceTestHooks m_testHooks;
        void TickApproachTest(double now, bool loading);
        void TickDepartureRaceTest(double now, bool loading);
        bool InjectDepartureRace(DepartureReport& value, double nowSeconds);
#endif
        CompanionStagger m_companionStagger;
        std::uint32_t m_lastFollowerTarget{};
        std::uint32_t m_suppressedCompanion{};
        double m_nextCompanionBindAt{};
        EnvironmentEvidenceTracker m_evidence;
        PlayerActivityTracker m_activity;
        MotionDeferralTracker m_motion;
        DoorTransit m_doorTransit;
        DoorTransit m_cockpitTransit;
        double m_nextCockpitProbeAt{};
        DepartureIntent m_departure;
        AirlockCycle m_airlock;
        double m_nextDepartureScanAt{};
        bool m_anticipatingDeparture{};
        VanillaPresentationObserver m_vanilla;
        EnvironmentClass m_environmentClass{ EnvironmentClass::Unknown };
        EnvironmentSource m_environmentSource{ EnvironmentSource::Unknown };
        std::uint16_t m_environmentProbeCountdown{};
        bool m_needsReconcile{ true };
        bool m_wasLoading{};
        bool m_confirmEnvironmentFromAdoption{};
        bool m_protocolDiagnosticsFollowup{};
        bool m_perfResetPending{};
        DeferralReason m_loggedDeferral{ DeferralReason::None };
        std::uint32_t m_loggedFallbacks{};
        bool m_vanillaReassertLogged{};
    };
}
