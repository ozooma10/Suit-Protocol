#pragma once

#include "Core/LiveSettings.h"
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
#include "Integration/FollowerRoster.h"
#include "Integration/RuntimeServiceTestHooks.h"

#include <atomic>
#include <mutex>
#include <set>
#include <optional>
#include <tuple>
#include <utility>
#include <variant>
#include <vector>

namespace SuitProtocol
{
    class ActorFrame;

    // Owns the protocol and runs it once per engine frame. Producers on any
    // thread enqueue commands; all engine work happens in Tick.
    class RuntimeService final :
        public RE::BSTEventSink<RE::TESLoadGameEvent>,
        public RE::BSTEventSink<RE::TESEquipEvent>,
        public RE::BSTEventSink<RE::TESActorActivatedRefEvent>,
        public RE::BSTEventSink<RE::TakeoffMenu_ExitShip>
    {
    public:
        RE::TESObjectARMO* StudioHelmet() const {
            if (!m_runtime) return nullptr;
            m_runtime->InvalidateEquippedHelmet();
            return RE::TESForm::LookupByID<RE::TESObjectARMO>(m_runtime->EquippedHelmetForm());
        }
        StarfieldRuntime* StudioPlayer() const { return m_runtime.get(); }
        enum class Action : std::uint8_t
        {
            Toggle,
            HelmetHold,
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
        void QueueReconcile() { Enqueue(ReconcileCommand{ ReconcileOrigin::Forced }); }
        void QueueApplySettings(LiveSettings settings);
        void QueueCompanion(CompanionAction action, std::uint32_t actor, bool sealed = true);
        void QueueFollowerReport(std::int32_t token, FollowerSnapshot members)
        { Enqueue(FollowerReport{ token, std::move(members) }); }
        bool IsFollowerWatchCurrent(std::int32_t token) const
        { return token == m_followerWatchToken.load(std::memory_order_acquire); }
        void QueueFollowerWatch(std::int32_t token, bool ready, std::vector<std::uint32_t> actors)
        { if (token > 0 && IsFollowerWatchCurrent(token)) Enqueue(FollowerWatchReport{ token, ready, std::move(actors) }); }
        void QueueDepartureReport(std::int32_t token, std::uint32_t cell, std::uint32_t door, bool accessible)
        { Enqueue(DepartureReport{ token, cell, door, accessible }); }
        void QueueAirlockReport(std::int32_t token, std::uint32_t cell, AirlockSnapshot sample)
        { Enqueue(AirlockReport{ token, cell, std::move(sample) }); }
        // Private-fixture commands; only test-hook builds bind natives that call these.
        void QueueCockpitTest(int action);
        void QueueFollowerDelayTest(float seconds);
        void QueueCleanupDelayTest(float seconds);
        void QueueDepartureRaceTest(int action);
        void QueueApproachTest(float x0, float y0, float x1, float y1, float z, float seconds);

        RE::BSEventNotifyControl ProcessEvent(const RE::TakeoffMenu_ExitShip&, RE::BSTEventSource<RE::TakeoffMenu_ExitShip>*) override;

        RE::BSEventNotifyControl ProcessEvent(const RE::TESLoadGameEvent&, RE::BSTEventSource<RE::TESLoadGameEvent>*) override;
        RE::BSEventNotifyControl ProcessEvent(const RE::TESEquipEvent& event, RE::BSTEventSource<RE::TESEquipEvent>*) override;
        RE::BSEventNotifyControl ProcessEvent(const RE::TESActorActivatedRefEvent& event, RE::BSTEventSource<RE::TESActorActivatedRefEvent>*) override;

    private:
        enum class ReconcileOrigin : std::uint8_t { Forced, Load };
        struct EnvironmentCommand { EnvironmentClass environment; std::uint64_t generation; };
        struct ApplySettingsCommand { LiveSettings settings; };
        struct EquipmentCommand { std::uint32_t actorID; std::uint32_t formID; bool equipped; };
        struct CompanionCommand { CompanionAction action; std::uint32_t actorID; bool sealed; };
        struct FollowerReport { std::int32_t token; FollowerSnapshot members; };
        struct FollowerWatchReport { std::int32_t token; bool ready; std::vector<std::uint32_t> actors; };
        struct ActivationCommand { std::uint32_t formID; };
        struct CockpitExitCommand { CockpitDeparture sample; double receivedAt; };
        using CockpitTestCommand = RuntimeServiceTestHooks::CockpitTestCommand;
        using FollowerDelayTestCommand = RuntimeServiceTestHooks::FollowerDelayTestCommand;
        using CleanupDelayTestCommand = RuntimeServiceTestHooks::CleanupDelayTestCommand;
        using DepartureRaceTestCommand = RuntimeServiceTestHooks::DepartureRaceTestCommand;
        using ApproachTestCommand = RuntimeServiceTestHooks::ApproachTestCommand;
        // native: answered on the frame drain, not by the Papyrus adapter.
        struct DepartureReport { std::int32_t token; std::uint32_t cell, door; bool accessible; bool native{}; };
        // native: answered on the frame drain, not by the Papyrus adapter.
        struct AirlockReport { std::int32_t token; std::uint32_t cell; AirlockSnapshot sample; bool native{}; };
        struct ReconcileCommand { ReconcileOrigin origin; };
        using Command = std::variant<Request, EnvironmentCommand, ApplySettingsCommand, EquipmentCommand,
            ActivationCommand, DepartureReport, AirlockReport, ReconcileCommand, CompanionCommand, FollowerReport,
            CockpitTestCommand, FollowerDelayTestCommand, CleanupDelayTestCommand, ApproachTestCommand, DepartureRaceTestCommand,
            CockpitExitCommand, Action, FollowerWatchReport>;
        struct CommandEnvelope
        {
            Command command;
            std::uint64_t epoch{};
        };
        RuntimeService();
        bool InitializeOnFrame();
        void Enqueue(Command command);

        void RefreshPlayerEnvironment(double now);
        void TrackLifecycle(bool loading);
        void ResetWorld();
        struct CommandContext { bool loading; double nowSeconds; };
        static bool CanWaitForWorld(const Command& command);
        void SuspendWorldCommands();
        static bool AcceptCommand(const Command& command, bool current);
        void DrainCommands(bool loading, std::uint64_t epoch);
        void Handle(const Request& value, const CommandContext& context);
        void Handle(EquipmentCommand& value, const CommandContext& context);
        void Handle(CompanionCommand& value, const CommandContext& context);
        void Handle(FollowerReport& value, const CommandContext& context);
        void Handle(FollowerWatchReport& value, const CommandContext& context);
        void Handle(ActivationCommand& value, const CommandContext& context);
        void Handle(CockpitExitCommand& value, const CommandContext& context);
        // Test-hook handlers; production builds link no-op stubs.
        void Handle(FollowerDelayTestCommand& value, const CommandContext& context);
        void Handle(CleanupDelayTestCommand& value, const CommandContext& context);
        void Handle(DepartureRaceTestCommand& value, const CommandContext& context);
        void Handle(ApproachTestCommand& value, const CommandContext& context);
        void Handle(CockpitTestCommand& value, const CommandContext& context);
        void Handle(DepartureReport& value, const CommandContext& context);
        void Handle(AirlockReport& value, const CommandContext& context);
        void Handle(EnvironmentCommand& value, const CommandContext& context);
        void Handle(ApplySettingsCommand& value, const CommandContext& context);
        void Handle(ReconcileCommand& value, const CommandContext& context);
        void Handle(Action& value, const CommandContext& context);
        void HandleEquipmentChange(const EquipmentCommand& command);
        void HandleActivation(const ActivationCommand& command, double nowSeconds);
        void ObserveDeparture(double nowSeconds, bool loading);
        void ObserveCockpit(double nowSeconds, bool loading);
        void UpdateDeparture(double nowSeconds);
        void QueryAirlock(const AirlockCycle::Query& query);
        // A nominated exit and the player's current range to it; door 0 means none.
        struct DepartureSighting { std::uint32_t door{}; float metres{}; std::array<float, 3> toDoor{}; };
        DepartureSighting DepartureTarget() const;
        DepartureSighting SightDeparture(double nowSeconds);
        void HandleCompanion(const CompanionCommand& command);
        void BindCompanion(std::uint32_t actor, bool restoring, bool automatic = false);
        void PollFollower(double nowSeconds);
        void ResetFollowerWatch();
        void ObserveFollowers(FollowerSnapshot members, double now);
        void RefreshFollowingActors(double now);
        void RefreshEquipmentActors();
        void CrossCheckFollower(const FollowerReport& report);
        void CrossCheckDeparture(const DepartureReport& report);
        void CrossCheckAirlock(const AirlockReport& report);
        void TickCompanion(double nowSeconds, bool loading, bool animationAvailable, const Status& player);
        void ExecuteReconciliation(ReconcileOrigin origin);
        void ObserveVanillaPresentation(ActorFrame& frame, const Status& status);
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
        bool m_worldCommandsOpen{}; // Protected by m_commandLock.
        std::vector<CommandEnvelope> m_commands;
        CockpitDeparture m_cockpitSample; // Protected by m_commandLock, including callback reads.
        std::uint64_t m_cockpitSampleEpoch{};
        std::atomic<std::uint64_t> m_commandEpoch{ 1 };
        std::atomic_bool m_environmentReportsAccepted{};
        std::atomic_bool m_worldResetPending{};
        std::atomic<std::shared_ptr<const std::set<std::uint32_t>>> m_equipmentActors;

        // Frame-drain side. Recursive: scene callbacks re-enter during scene start/stop.
        mutable std::recursive_mutex m_protocolLock;
        LiveSettings m_settings;
        HelmetVariation m_variation;
        std::unique_ptr<StarfieldRuntime> m_runtime;
        std::unique_ptr<Protocol> m_protocol;
        std::map<std::uint32_t, std::unique_ptr<CompanionSession>> m_companions;
        std::set<std::uint32_t> m_followingActors;
        std::set<std::uint32_t> m_suppressedCompanions;
        FollowerDiscovery m_followers;
        FollowerWatch m_followerWatch;
        std::atomic<std::int32_t> m_followerWatchToken{};
        // The most recent native read determines who supplies the roster.
        bool m_nativeFollowers{};
        double m_nextNativeFollowerAt{};
        std::optional<std::pair<FollowerMembers, FollowerSnapshot>> m_loggedFollowerCheck;
        // Fixture state and hook points; inert stubs in production builds.
        using ApproachTestPath = RuntimeServiceTestHooks::ApproachTestPath;
        RuntimeServiceTestHooks m_testHooks;
        void TickApproachTest(double now, bool loading);
        void TickDepartureRaceTest(bool loading);
        bool InjectDepartureRace(DepartureReport& value, double nowSeconds);
        CompanionStagger m_companionStagger;
        std::optional<Request> m_frameManualCommand;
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
        // The last full reference scan: where the player stood and what it found.
        struct DepartureScan { std::uint32_t cell{}; std::array<float, 3> origin{}; DepartureSighting sighting{}; double refreshAt{}; };
        DepartureScan m_departureScan;
        // Production uses Papyrus when the native query is unavailable.
        // Test builds retain the native answer for same-token comparison.
        bool m_nativeDeparture{};
        std::optional<DepartureReport> m_nativeDepartureAnswer;
        std::optional<std::tuple<std::uint32_t, bool, bool>> m_loggedDepartureCheck;
        // The same arrangement for airlock chamber snapshots.
        bool m_nativeAirlock{};
        std::optional<AirlockReport> m_nativeAirlockAnswer;
        std::optional<std::pair<AirlockSnapshot, AirlockSnapshot>> m_loggedAirlockCheck;
        bool m_anticipatingDeparture{};
        VanillaPresentationObserver m_vanilla;
        EnvironmentClass m_environmentClass{ EnvironmentClass::Unknown };
        EnvironmentSource m_environmentSource{ EnvironmentSource::Unknown };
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
