#include "RuntimeService.h"
#include "Integration/HelmetGripRuntime.h"
#include "Integration/FirstPersonHelmet.h"
#include "Integration/PapyrusDispatch.h"
#include "Core/AutomaticDeferral.h"
#include "Integration/ActorFrame.h"
#include "Core/DiagnosticNames.h"

#include "Integration/OSFEngineAPI.h"
#include "Integration/PresentationPersistence.h"
#include "Integration/CockpitExit.h"
#include "Integration/AirlockAccess.h"
#include "Integration/DepartureAccess.h"
#include "RE/M/Main.h"
#include "Util/FrameProfiler.h"
#include "Util/CellReferences.h"

#include <array>
#include <cmath>
#include <memory>

namespace SuitProtocol
{
    namespace
    {
        double NowSeconds()
        {
            return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
        }

        bool HasPlayerWorld()
        {
            if (EngineMutationBlocked()) return false;
            // The player singleton can survive a return to the title screen,
            // including while the console is open over MainMenu.
            static const RE::BSFixedString mainMenu{ "MainMenu" };
            auto* ui = RE::UI::GetSingleton();
            if (!ui || ui->IsMenuOpen(mainMenu)) return false;
            auto* player = RE::PlayerCharacter::GetSingleton();
            return player && player->parentCell && player->parentCell->IsAttached();
        }

        // SFSE supplies a beat, never an engine execution context. Animation owns
        // the verified frame drain and cancels queued work on world replacement.
        class FrameTickTask final : public SFSE::ITaskDelegate
        {
        public:
            explicit FrameTickTask(const OSF::API::OSFEngineAPI* engine) : m_engine(engine) {}

            void Run() override
            {
                if (m_pending.exchange(true, std::memory_order_acq_rel)) return;
                const bool posted = m_engine->Post([](void* context, bool execute) {
                    auto& self = *static_cast<FrameTickTask*>(context);
                    try {
                        if (execute) RuntimeService::Get().Tick();
                    } catch (...) {
                        REX::ERROR("[Runtime] helmet frame processing failed");
                    }
                    self.m_pending.store(false, std::memory_order_release);
                }, this);
                if (!posted) m_pending.store(false, std::memory_order_release);
            }

            void Destroy() override {} // Permanent task and callback context have process lifetime.

        private:
            const OSF::API::OSFEngineAPI* m_engine;
            std::atomic_bool m_pending{};
        };
    }

    RuntimeService::RuntimeService() :
        m_followerWatch(static_cast<std::int32_t>(std::chrono::steady_clock::now().time_since_epoch().count() & 0x7FFFFFFF))
    {}

    RuntimeService& RuntimeService::Get()
    {
        // Settings and Animation callbacks retain this process-lifetime service.
        static auto* service = new RuntimeService;
        return *service;
    }

    bool RuntimeService::Initialize()
    {
        if (m_tickInstalled) return true;
        // No frame will ever drain the queue after a boot failure: close it,
        // or hotkeys and Papyrus callers fill it for the whole session.
        const auto fail = [this](const char* message) {
            REX::ERROR("[Runtime] {}", message);
            std::scoped_lock lock{ m_commandLock };
            m_initFailed = true;
            m_commands.clear();
            return false;
        };
        if (!m_gameVersionVerified) return fail("unsupported game version; Suit Protocol is disabled");
        const auto* tasks = SFSE::GetTaskInterface();
        const auto* engine = OSF::API::RequestEngineAPI();
        if (!tasks || tasks->Version() < SFSE::TaskInterface::kVersion || !engine) {
            return fail("SFSE tasks and OSF Animation Engine Services API 5.0 are required");
        }
        if (!PresentationPersistence::Register()) return fail("OSF per-save persistence required for cosmetic ownership");
        m_engineEventToken = engine->Subscribe([](OSF::API::EngineEvent event, void* context) {
            if (event != OSF::API::EngineEvent::WorldReset) return;
            auto& self = *static_cast<RuntimeService*>(context);
            self.m_followerWatchToken.store(0, std::memory_order_release);
            self.m_commandEpoch.fetch_add(1, std::memory_order_acq_rel);
            self.m_worldResetPending.store(true, std::memory_order_release);
            self.SuspendWorldCommands();
        }, this);
        if (!m_engineEventToken) return fail("Animation world-reset subscription failed");
        static FrameTickTask frameTickTask{ engine };
        tasks->AddPermanentTask(&frameTickTask);
        m_tickInstalled = true;
        REX::INFO("[Runtime] helmet processing scheduled through OSF Animation's frame service");
        return true;
    }

    bool RuntimeService::InitializeOnFrame()
    {
        FrameProfiler::TestScope scope{ PerfZone::Initialization };
        std::scoped_lock lock{ m_protocolLock };
        m_runtime = std::make_unique<StarfieldRuntime>(m_settings, m_gameVersionVerified, m_variation);
        if (!m_runtime->Initialize()) return false;
        m_protocol = std::make_unique<Protocol>(*m_runtime);

        // Reverified on installed 1.16.244 (Steam & Game Pass): ID 838217 is the source
        // object, whose vtable is ID 413939. CommonLib's getter is unmapped.
        static const REL::Relocation<RE::BSTEventSource<RE::TESActorActivatedRefEvent>*> activationSource{ REL::ID(838217) };
        static const REL::Relocation<std::uintptr_t> activationVtable{ REL::ID(413939) };
        if (*reinterpret_cast<const std::uintptr_t*>(activationSource.get()) != activationVtable.address()) {
            REX::ERROR("[Runtime] player activation event source mismatch");
            return false;
        }
        activationSource->RegisterSink(static_cast<RE::BSTEventSink<RE::TESActorActivatedRefEvent>*>(this));
        REX::INFO("[Runtime] registered verified player load-door activation guard");
        if (auto* source = CockpitExit::Source()) {
            source->RegisterSink(static_cast<RE::BSTEventSink<RE::TakeoffMenu_ExitShip>*>(this));
            REX::INFO("[Cockpit] registered verified Exit Ship event");
        } else REX::WARN("[Cockpit] Exit Ship binding unavailable; cockpit anticipation disabled");
        if (auto* source = RE::TESLoadGameEvent::GetEventSource()) source->RegisterSink(static_cast<RE::BSTEventSink<RE::TESLoadGameEvent>*>(this));
        if (auto* source = RE::TESEquipEvent::GetEventSource()) {
            source->RegisterSink(static_cast<RE::BSTEventSink<RE::TESEquipEvent>*>(this));
            REX::INFO("[Runtime] registered player weapon-equip interruption");
        }

        m_initialized = true;
        REX::INFO("[Runtime] Suit Protocol initialized in {} mode", m_settings.mode == BehaviorMode::Automatic ? "Automatic" : "Manual");
        return true;
    }

    void RuntimeService::Enqueue(Command command)
    {
        std::scoped_lock lock{ m_commandLock };
        if (m_initFailed || (!m_worldCommandsOpen && !CanWaitForWorld(command))) return;
        m_commands.push_back({ std::move(command), m_commandEpoch.load(std::memory_order_acquire) });
    }

    void RuntimeService::QueueEnvironment(EnvironmentClass environment)
    {
        if (m_environmentReportsAccepted.load(std::memory_order_acquire)) Enqueue(EnvironmentCommand{ environment, m_evidence.Generation() });
    }

    void RuntimeService::QueueApplySettings(LiveSettings settings)
    {
        // Coalesce: only the newest settings snapshot matters.
        std::scoped_lock lock{ m_commandLock };
        if (m_initFailed) return;
        const auto epoch = m_commandEpoch.load(std::memory_order_acquire);
        for (auto& envelope : m_commands) {
            if (auto* existing = std::get_if<ApplySettingsCommand>(&envelope.command)) {
                existing->settings = std::move(settings);
                envelope.epoch = epoch;
                return;
            }
        }
        m_commands.push_back({ ApplySettingsCommand{ std::move(settings) }, epoch });
    }

    void RuntimeService::QueueCompanion(CompanionAction action, std::uint32_t actor, bool sealed)
    {
        Enqueue(CompanionCommand{ action, actor, sealed });
    }

    void RuntimeService::Tick()
    {
        if (!HasPlayerWorld()) {
            SuspendWorldCommands();
            m_protocolDiagnosticsFollowup = false;
            m_wasLoading = true;
            return;
        }
        if (!m_initialized) {
            if (m_initFailed) return;
            if (!InitializeOnFrame()) {
                std::scoped_lock lock{ m_commandLock };
                m_initFailed = true;
                m_commands.clear();
                REX::ERROR("[Runtime] Suit Protocol could not start; helmets keep the vanilla presentation");
                return;
            }
        }

        auto& profiler = FrameProfiler::Get();
        profiler.BeginFrame();
        const double nowSeconds = NowSeconds();
        const bool animationReady = m_runtime->AnimationAvailable();
        if (animationReady && !m_sceneEventToken) {
            m_sceneEventToken = m_runtime->RegisterSceneEventCallback(&OnSceneEvent, this, 0,
                OSF::API::SceneEventType::kCue | OSF::API::SceneEventType::kSceneEnd);
            if (m_sceneEventToken) REX::INFO("[Runtime] registered synchronous OSF native scene events (token {:#018x})", m_sceneEventToken);
        }
        const bool animationAvailable = animationReady && m_sceneEventToken;

        const bool loading = m_runtime->IsLoading();
        m_environmentReportsAccepted.store(!loading, std::memory_order_release);

        std::unique_lock lock{ m_protocolLock, std::defer_lock };
        {
            FrameProfiler::TestScope wait{ PerfZone::ProtocolLockWait };
            lock.lock();
        }
        TrackLifecycle(loading);
        const auto commandEpoch = m_commandEpoch.load(std::memory_order_acquire);
        if (m_worldResetPending.exchange(false, std::memory_order_acq_rel)) ResetWorld();
        std::optional<EnvironmentProbe> probe;
        if (!loading) {
            const bool motion = HelmetPolicyCadence::NeedsFreshPolicy(m_protocol->GetStatus()) ||
                m_anticipatingDeparture || m_departure.Armed() || m_airlock.Active(nowSeconds);
            const auto sampling = m_needsReconcile || !m_evidence.HaveProbe() ? EnvironmentSampling::Immediate :
                motion ? EnvironmentSampling::Motion : EnvironmentSampling::Idle;
            probe = m_runtime->ProbeEnvironment(nowSeconds, m_evidence.Identity(), sampling);
        }
        if (m_needsReconcile && !loading) {
            ExecuteReconciliation(ReconcileOrigin::Load);
            m_needsReconcile = false;
        }
        // Advance the report generation on every loading frame, even when no
        // cached evidence exists, so delayed pre-load enqueues go stale.
        if (loading) ResetEnvironmentEvidence();
        else if (probe) UpdateEnvironmentProbe(*probe, probe->identity != m_evidence.Identity());
        TickApproachTest(nowSeconds, loading);
        ObserveDeparture(nowSeconds, loading);
        ObserveCockpit(nowSeconds, loading);
        m_airlock.Observe(m_evidence.Identity().cellFormID, !loading && m_settings.mode == BehaviorMode::Automatic, nowSeconds);
        if (const auto query = m_airlock.Poll(nowSeconds)) QueryAirlock(*query);
        {
            FrameProfiler::Scope scope{ PerfZone::DrainCommands };
            m_frameManualCommand.reset();
            DrainCommands(loading, commandEpoch);
        }
        ActorFrame frame{ *m_runtime, *m_protocol, m_activity, m_motion, nowSeconds, loading, animationAvailable };
        {
            FrameProfiler::Scope scope{ PerfZone::ProxyMaintenance };
            m_runtime->TickProxyMaintenance(loading);
        }

        const bool automatic = m_settings.mode == BehaviorMode::Automatic;
        if (frame.ObserveActivity(automatic)) {
            REX::INFO("[Automatic] combat ended; automatic motion waits {:.2f}s", kPostCombatCalmSeconds);
        }
        if (loading) {
            ForgetVanillaDecision();
            m_companionStagger.Reset();
        }

        auto status = m_protocol->GetStatus();
        std::optional<InterruptReason> blocker;
        {
            FrameProfiler::Scope scope{ PerfZone::AvailabilityCheck };
            blocker = frame.CheckAvailability(status);
        }
        if (!loading) FirstPersonHelmet::Tick(*m_protocol);
        if (m_protocolDiagnosticsFollowup && !loading && blocker != InterruptReason::Menu) {
            m_protocolDiagnosticsFollowup = false;
            REX::INFO("[ProtocolDump] follow-up after diagnostic menu closed");
            LogProtocolDiagnostics();
        }
        UpdateDeparture(nowSeconds);
        status = m_protocol->GetStatus();

        // Automatic mode is presentation-layer interception: observe vanilla's
        // decision, hold the committed state, then perform it as motion.
        {
            FrameProfiler::Scope scope{ PerfZone::PolicyObservation };
            if (automatic && !loading && !m_anticipatingDeparture) {
                ObserveVanillaPresentation(frame, status);
                status = m_protocol->GetStatus();
            }
        }
        if (!loading) m_runtime->MaintainHelmetPresentation();

        // Door transit and deferral only matter while automatic motion waits to start.
        const bool automaticPending = status.pending && IsAutomaticRequest(*status.pending);
        if (!automaticPending || status.pending->target != TargetState::Unsealed) m_doorTransit.Reset();
        const auto deferral = !loading && automaticPending && !status.active ? ReadAutomaticDeferral(blocker, nowSeconds) : DeferralReason::None;
        LogDeferral(deferral, status.pending.has_value());
        {
            FrameProfiler::Scope scope{ PerfZone::ProtocolTick };
            frame.TickProtocol(m_environmentClass, blocker, deferral);
        }
        TickDepartureRaceTest(loading);
        status = m_protocol->GetStatus();
        if (const auto fallbacks = status.automaticFallbacks; fallbacks != m_loggedFallbacks) {
            REX::INFO("[Automatic] used the vanilla instant swap (deferral={}, total={})", EnumName(deferral, kDeferralNames), fallbacks);
            m_loggedFallbacks = fallbacks;
        }
        {
            FrameProfiler::Scope scope{ PerfZone::HairMaintenance };
            m_runtime->TickHairVisibility(loading);
        }

        if (!loading) m_companionStagger.Observe(nowSeconds, frame.Cell(), status);
        // Exit Ship can arrive after the frame timestamp but before its command
        // is drained. Companion arrival windows use that event's time, so their
        // first observation must be sampled after the drain as well.
        TickCompanion(NowSeconds(), loading, animationAvailable, status);
        if (profiler.EndFrame() >= profiler.SpikeThresholdMs()) REX::INFO("[Perf] slow frame: {}", profiler.FormatLastFrame());
        if (std::exchange(m_perfResetPending, false)) {
            profiler.Reset();
            REX::INFO("[Perf] counters reset at frame boundary");
        }
    }

    void RuntimeService::RefreshPlayerEnvironment(double now)
    {
        if (const auto probe = m_runtime->ProbeEnvironment(now, m_evidence.Identity(), EnvironmentSampling::Immediate))
            UpdateEnvironmentProbe(*probe, probe->identity != m_evidence.Identity());
    }

    void RuntimeService::TrackLifecycle(bool loading)
    {
        if (loading || loading != m_wasLoading) m_runtime->InvalidateEquippedHelmet();
        if (loading == m_wasLoading) return;
        m_wasLoading = loading;
        const auto epoch = m_commandEpoch.fetch_add(1, std::memory_order_acq_rel) + 1;
        m_testHooks.ResetLifecycle();
        REX::INFO("[Command] lifecycle epoch {} on {} loading", epoch, loading ? "entering" : "leaving");
    }

    void RuntimeService::ResetWorld()
    {
        FirstPersonHelmet::Reset();
        Grip::ResetWorld();
        for (auto& [id, session] : m_companions) session->DiscardRetiredWorld();
        m_companions.clear();
        m_followingActors.clear();
        m_suppressedCompanions.clear();
        RefreshEquipmentActors();
        m_followers.Reset();
        ResetFollowerWatch();
        m_testHooks = {};
        m_companionStagger.Reset();
        m_departure.Reset();
        m_airlock.Reset();
        m_cockpitTransit.Reset();
        m_anticipatingDeparture = false;
        m_nextCompanionBindAt = 0;
        m_runtime->ResetHelmetSceneAppearance();
        m_variation.Reset();
        m_runtime->InvalidateEquippedHelmet();
        m_protocol->ResetForLoad();
        m_runtime->ResetHairVisibilityForLoad();
        m_runtime->ResetProxyForLoad();
        ResetEnvironmentEvidence();
        ForgetVanillaDecision();
        m_needsReconcile = true;
    }

    bool RuntimeService::CanWaitForWorld(const Command& command)
    {
        const auto* reconcile = std::get_if<ReconcileCommand>(&command);
        return std::holds_alternative<ApplySettingsCommand>(command) || (reconcile && reconcile->origin == ReconcileOrigin::Load);
    }

    void RuntimeService::SuspendWorldCommands()
    {
        m_environmentReportsAccepted.store(false, std::memory_order_release);
        std::scoped_lock lock{ m_commandLock };
        if (std::exchange(m_worldCommandsOpen, false))
            std::erase_if(m_commands, [](const CommandEnvelope& entry) { return !CanWaitForWorld(entry.command); });
    }

    bool RuntimeService::AcceptCommand(const Command& command, bool current)
    {
        // Explicit environment reports carry their own evidence generation.
        if (current || CanWaitForWorld(command) || std::holds_alternative<EnvironmentCommand>(command)) return true;
        const auto* action = std::get_if<Action>(&command);
        return action && (*action == Action::HelmetDiagnostics || *action == Action::ProtocolDiagnostics ||
            *action == Action::PerfDiagnostics || *action == Action::CompanionDiagnostics);
    }

    void RuntimeService::DrainCommands(bool loading, std::uint64_t epoch)
    {
        std::vector<CommandEnvelope> commands;
        {
            std::unique_lock lock{ m_commandLock, std::defer_lock };
            {
                FrameProfiler::TestScope wait{ PerfZone::CommandLockWait };
                lock.lock();
            }
            if (epoch != m_commandEpoch.load(std::memory_order_acquire)) return;
            m_worldCommandsOpen = true;
            commands.swap(m_commands);
        }
        FrameProfiler::Get().CountCommands(commands.size());
        const auto actions = std::count_if(commands.begin(), commands.end(), [](const auto& envelope) {
            return !std::holds_alternative<FollowerReport>(envelope.command) &&
                !std::holds_alternative<FollowerWatchReport>(envelope.command) &&
                !std::holds_alternative<DepartureReport>(envelope.command) &&
                !std::holds_alternative<AirlockReport>(envelope.command);
        });
        if (actions) REX::INFO("[Command] processing {} queued command(s)", actions);

        // Sample after taking the queue: cockpit events may arrive after the
        // frame timestamp, and every accepted command uses this coherent time.
        const CommandContext context{ loading, NowSeconds() };
        for (auto& envelope : commands) {
            if (!AcceptCommand(envelope.command, !loading && envelope.epoch == epoch)) {
                REX::INFO("[Command] discarded stale or lifecycle-blocked command (kind={})", envelope.command.index());
                continue;
            }
            // These commands can act on helmet safety or write presentation in
            // this drain, before a pending transition reaches the next tick.
            const auto& command = envelope.command;
            const auto* action = std::get_if<Action>(&command);
            const auto* equipment = std::get_if<EquipmentCommand>(&command);
            if (!loading && (std::holds_alternative<Request>(command) || std::holds_alternative<ActivationCommand>(command) ||
                std::holds_alternative<CockpitExitCommand>(command) || std::holds_alternative<EnvironmentCommand>(command) ||
                std::holds_alternative<ReconcileCommand>(command) || std::holds_alternative<ApplySettingsCommand>(command) ||
                (equipment && equipment->actorID == 0x14) || (action && (*action == Action::Toggle || *action == Action::HelmetHold))))
                RefreshPlayerEnvironment(context.nowSeconds);
            std::visit([&](auto& value) { Handle(value, context); }, envelope.command);
        }
    }

    void RuntimeService::Handle(const Request& value, const CommandContext&)
    {
        m_protocol->Submit(value);
        if (value.kind == RequestKind::Manual && m_settings.mode == BehaviorMode::Manual && m_settings.companionEnabled &&
            m_protocol->GetStatus().manualOverride == value.target)
            m_frameManualCommand = value;
    }

    void RuntimeService::Handle(EquipmentCommand& value, const CommandContext&)
    {
        m_suppressedCompanions.erase(value.actorID);
        if (value.actorID == 0x14) HandleEquipmentChange(value);
        else if (auto it = m_companions.find(value.actorID); it != m_companions.end()) it->second->EquipmentChanged();
    }

    void RuntimeService::Handle(CompanionCommand& value, const CommandContext&)
    {
        HandleCompanion(value);
    }

    void RuntimeService::Handle(FollowerWatchReport& value, const CommandContext& context)
    {
        if (!IsFollowerWatchCurrent(value.token) || !m_settings.companionEnabled) return;
        if (value.ready) {
            if (!m_followerWatch.Acknowledge(value.token, std::move(value.actors), context.nowSeconds)) return;
            REX::INFO("[Follower] event subscriptions ready");
        } else {
            if (!m_followerWatch.AcceptEvent(value.token, std::move(value.actors))) return;
            FrameProfiler::Get().CountFollowerEvent();
        }
        m_nextNativeFollowerAt = 0.0;
        if (!m_nativeFollowers) m_followers.RestartPolling();
    }

    void RuntimeService::Handle(FollowerReport& value, const CommandContext& context)
    {
        if (m_nativeFollowers) {
            if constexpr (kTestHooks) {
                if (m_followers.Accept(value.token, context.nowSeconds)) CrossCheckFollower(value);
            }
            return;
        }
        if (m_followers.Accept(value.token, context.nowSeconds))
            ObserveFollowers(std::move(value.members), context.nowSeconds);
    }

    void RuntimeService::Handle(ActivationCommand& value, const CommandContext& context)
    {
        HandleActivation(value, context.nowSeconds);
    }

    void RuntimeService::Handle(CockpitExitCommand& value, const CommandContext& context)
    {
        const auto now = context.nowSeconds;
        const auto cell = m_evidence.Identity().cellFormID;
        const bool accepted = m_settings.mode == BehaviorMode::Automatic && m_runtime->HasEquippedHelmet() && value.sample.Accept(value.receivedAt, now, cell, m_environmentClass);
        REX::INFO("[Cockpit] Exit Ship accepted={} current={} delayMs={:.1f} source={:08X} marker={:08X} destination={:08X} environment={} currentCell={:08X}",
            accepted, true, (now - value.receivedAt) * 1000.0, value.sample.source,
            value.sample.marker, value.sample.destination, EnumName(value.sample.environment, kEnvironmentNames), cell);
        if (accepted) {
            m_protocol->SealForCockpitDeparture();
            // Recording the cabin is provisional. The companion
            // requires a fresh matching roster before sealing, so a
            // query delayed by travel need not lose this event.
            if (m_settings.companionEnabled) {
                for (auto& [id, session] : m_companions) {
                    if constexpr (kTestHooks) REX::INFO("[CompanionTest] cockpit followerState={} actor={:08X}",
                        static_cast<int>(m_followers.StateFor(id, now)), id);
                    session->ArmCockpitArrival(value.sample.source, value.receivedAt);
                }
            }
            if (cell == value.sample.source) m_cockpitTransit.Begin(cell, now);
            REX::INFO("[Cockpit] committed instant seal for Exit Ship; visual={}", m_runtime->VisualSealed());
        }
    }

    void RuntimeService::Handle(DepartureReport& value, const CommandContext& context)
    {
        if (!value.native && m_nativeDeparture) {
            if constexpr (kTestHooks) CrossCheckDeparture(value);
            return;
        }
        if (value.cell == m_departure.Cell() && value.door == m_departure.Door()) {
            const bool race = InjectDepartureRace(value, context.nowSeconds);
            const auto destination = value.accessible ? m_runtime->ProbeDepartureDestination(value.door) : StarfieldRuntime::DepartureDestination{};
            const bool wasActive = m_departure.Active(context.nowSeconds);
            const bool firstReport = !m_departure.Reported();
            if (m_departure.Complete(value.token, value.cell, value.door, destination.cell, destination.environment, context.nowSeconds) &&
                (firstReport || wasActive != m_departure.Active(context.nowSeconds))) {
                REX::INFO("[Departure] door={:08X} source={:08X} destinationDoor={:08X} destination={:08X} environment={}",
                    value.door, value.cell, destination.door, destination.cell, EnumName(destination.environment, kEnvironmentNames));
            }
            if (race) REX::INFO("[DepartureRaceTest] after denied refresh active={} destination={:08X}",
                m_departure.Active(context.nowSeconds), m_departure.Destination());
        }
    }

    void RuntimeService::Handle(AirlockReport& value, const CommandContext& context)
    {
        if (!value.native && m_nativeAirlock) {
            if constexpr (kTestHooks) CrossCheckAirlock(value);
            return;
        }
        if (!value.native && value.cell == m_evidence.Identity().cellFormID)
            RefreshPlayerEnvironment(context.nowSeconds);
        const auto now = context.nowSeconds;
        const bool wasActive = m_airlock.Active(now), hadProgress = m_airlock.Progress();
        if (value.cell == m_evidence.Identity().cellFormID && m_settings.mode == BehaviorMode::Automatic &&
            m_airlock.Complete(value.token, value.cell, value.sample,
                m_runtime->ProbeAirlockExterior(value.sample.outsideDoor), m_runtime->InSafeAirlockInterior(),
                m_runtime->CanHideHelmet(), now) &&
            (!wasActive || wasActive != m_airlock.Active(now) || hadProgress != m_airlock.Progress())) {
            REX::INFO("[Airlock] active={} progress={} chamber={:08X} outer={:08X} innerState={} outerState={} occupied={} safeInside={}",
                m_airlock.Active(now), m_airlock.Progress(), value.sample.volume, value.sample.outsideDoor,
                value.sample.insideState, value.sample.outsideState, value.sample.inChamber, m_runtime->InSafeAirlockInterior());
        }
    }

    void RuntimeService::Handle(EnvironmentCommand& value, const CommandContext& context)
    {
        // Explicit reports are stamped with the evidence generation instead.
        if (context.loading) {
            REX::INFO("[Command] discarded explicit environment during loading");
        } else if (!m_evidence.ApplyExplicitReport(value.environment, value.generation)) {
            REX::INFO("[Command] discarded stale explicit environment generation {} (current {})", value.generation, m_evidence.Generation());
        } else {
            if (value.environment == EnvironmentClass::Unknown) REX::INFO("[Command] explicit environment released to classifier");
            else REX::INFO("[Command] explicit environment -> {}", EnumName(value.environment, kEnvironmentNames));
            ReclassifyEnvironment();
        }
    }

    void RuntimeService::Handle(ApplySettingsCommand& value, const CommandContext&)
    {
        const auto modeWas = m_settings.mode;
        if (value.settings.companionEnabled != m_settings.companionEnabled || value.settings.mode != modeWas) {
            m_frameManualCommand.reset();
            m_suppressedCompanions.clear();
        }
        if (value.settings.companionEnabled != m_settings.companionEnabled) {
            m_followers.Reset();
            ResetFollowerWatch();
            m_followingActors.clear();
            RefreshEquipmentActors();
            if (!value.settings.companionEnabled) FollowerRoster::Subscribe(0);
        }
        m_settings = value.settings;
        m_runtime->ApplySettings(value.settings);
        for (auto& [id, session] : m_companions) session->ApplySettings(value.settings);
        if (modeWas != m_settings.mode) {
            REX::INFO("[Command] mode -> {}", EnumName(m_settings.mode, kModeNames));
            // Entering Automatic adopts whatever vanilla shows now.
            ForgetVanillaDecision();
            m_departure.Reset();
            m_airlock.Reset();
            if (m_settings.mode != BehaviorMode::Automatic) m_activity.CancelPostCombatHold();
        }
    }

    void RuntimeService::Handle(ReconcileCommand& value, const CommandContext& context)
    {
        if (value.origin == ReconcileOrigin::Load) ResetFollowerWatch();
        if (context.loading) m_needsReconcile = true;
        else ExecuteReconciliation(value.origin);
    }

    void RuntimeService::Handle(Action& action, const CommandContext& context)
    {
        if (context.loading && action != Action::PerfDiagnostics) return;
        if (action == Action::Toggle || action == Action::HelmetHold) {
            // Travel can rebuild worn inventory after the last equipment event.
            m_runtime->InvalidateEquippedHelmet();
            if (m_runtime->HelmetPresentationExcluded()) {
                m_runtime->Notify("STARBORN SUIT USES VANILLA VISIBILITY");
                return;
            }
        }
        switch (action) {
        case Action::Toggle: {
            if (!m_runtime->HasEquippedHelmet()) {
                m_runtime->Notify("EQUIP A HELMET FIRST");
                break;
            }
            const auto target = TargetFor(!IsSealed(m_protocol->GetStatus().desired));
            REX::INFO("[Command] ToggleManual -> {}", EnumName(target, kTargetNames));
            Handle(Request{ .target = target, .kind = RequestKind::Manual }, context);
            break;
        }
        case Action::HelmetHold:
            REX::INFO("[Command] ToggleHelmetHold");
            if (!m_protocol->GetStatus().helmetHoldSceneHandle) {
                if (const auto blocker = m_runtime->TransitionBlocker(0)) {
                    REX::INFO("[Command] helmet hold rejected: {}", EnumName(*blocker, kInterruptReasonNames));
                    m_runtime->Notify("HANDS BUSY");
                    break;
                }
            }
            m_protocol->ToggleHelmetHold();
            break;
        case Action::HelmetDiagnostics: m_runtime->LogHelmetDiagnostics(); break;
        case Action::ProtocolDiagnostics: LogProtocolDiagnostics(); break;
        case Action::PerfDiagnostics: LogPerfDiagnostics(); break;
        case Action::CompanionDiagnostics: {
            const auto* members = m_followers.Members(context.nowSeconds);
            const auto logMember = [&](std::uint32_t id, FollowerState state) {
                REX::INFO("[Follower] state={} actor={:08X} target={:08X} suppressed={:08X} source={}", static_cast<int>(state),
                    id, state == FollowerState::Following ? id : 0, m_suppressedCompanions.contains(id) ? id : 0,
                    m_nativeFollowers || m_followers.Confirmed(context.nowSeconds).contains(id) ? "native" : "Papyrus");
            };
            const auto& confirmed = m_followers.Confirmed(context.nowSeconds);
            if (members) for (const auto& [id, state] : *members)
                if (!confirmed.contains(id)) logMember(id, state);
            for (const auto& [id, state] : confirmed) logMember(id, state);
            if ((!members || members->empty()) && confirmed.empty())
                logMember(0, members ? FollowerState::None : FollowerState::Unavailable);
            for (const auto& [id, session] : m_companions) session->Dump();
            if (m_companions.empty()) {
                const auto saved = PresentationPersistence::Companions();
                if (saved.empty()) REX::INFO("[Companion] no live session; saved binding 00000000");
                for (const auto& [id, state] : saved) REX::INFO("[Companion] no live session; saved binding {:08X}", id);
            }
            REX::INFO("[CompanionDump] end");
            break;
        }
        }
    }

    void RuntimeService::BindCompanion(std::uint32_t actorID, bool restoring, bool automatic)
    {
        if (m_companions.contains(actorID)) return;
        auto* actor = actorID && actorID != 0x14 ? RE::TESForm::LookupByID<RE::Actor>(actorID) : nullptr;
        if (!actor) {
            if (!automatic && !restoring) REX::WARN("[Companion] actor {:08X} is unavailable", actorID);
            return;
        }
        if (!restoring) {
            if (automatic) {
                const auto loaded = actor->loadedData.LockRead();
                if (!*loaded || !(*loaded)->data3D) return; // Retry when the follower arrives.
            }
            auto* npc = actor->GetNPC();
            auto* race = npc ? npc->GetRace() : nullptr;
            const auto* raceName = race ? race->GetFormEditorID() : nullptr;
            if (actor->IsDead() || !raceName || std::string_view{ raceName } != "HumanRace") {
                REX::WARN("[Companion] {:08X} is not a living human reference", actorID);
                if (automatic) m_suppressedCompanions.insert(actorID);
                return;
            }
        }
        auto session = std::make_unique<CompanionSession>(m_settings, m_gameVersionVerified, m_variation, actor, automatic);
        if (!session->Initialize(restoring)) {
            REX::WARN("[Companion] {:08X} binding rejected; requires loaded 3D and a fitted helmet", actorID);
            if (automatic && !restoring) m_suppressedCompanions.insert(actorID);
            return;
        }
        m_companions.emplace(actorID, std::move(session));
        RefreshEquipmentActors();
    }

    void RuntimeService::HandleCompanion(const CompanionCommand& command)
    {
        if (command.action == CompanionAction::Bind) {
            BindCompanion(command.actorID, false);
            return;
        }
        const auto it = m_companions.find(command.actorID);
        if (it == m_companions.end()) {
            REX::WARN("[Companion] command rejected: actor {:08X} is not the bound session", command.actorID);
            return;
        }
        if (command.action == CompanionAction::Release) {
            m_suppressedCompanions.insert(command.actorID);
            it->second->RequestRelease(CompanionReleaseReason::Explicit);
        }
        else it->second->RequestState(command.sealed);
    }

    void RuntimeService::ResetFollowerWatch()
    {
        m_followerWatchToken.store(0, std::memory_order_release);
        m_followerWatch.Reset();
        m_nextNativeFollowerAt = 0.0;
    }

    void RuntimeService::PollFollower(double nowSeconds)
    {
        if (const auto token = m_followerWatch.Begin(nowSeconds)) {
            m_followerWatchToken.store(*token, std::memory_order_release);
            if (!FollowerRoster::Subscribe(*token)) {
                static bool warned{};
                if (!std::exchange(warned, true)) REX::WARN("[Follower] event listener unavailable; using roster polling");
            }
        }
        // Prefer the synchronous roster. Test-hook builds also ask Papyrus
        // for a comparison while the native reader is available.
        if (nowSeconds >= m_nextNativeFollowerAt) {
            FrameProfiler::Get().CountFollowerRead();
            FollowerMembers confirmed;
            auto native = FollowerRoster::Read(confirmed);
            if constexpr (kTestHooks) if (nowSeconds < m_testHooks.followerUnavailableUntil) confirmed.clear();
            m_followers.ObservePartial(std::move(confirmed), nowSeconds);
            const bool recovering = !native || (kTestHooks && m_testHooks.followerUnavailableUntil > 0);
            m_nextNativeFollowerAt = nowSeconds + (recovering ? 0.25 : m_followerWatch.ReadInterval());
            if (native.has_value() != m_nativeFollowers) {
                m_followers.RestartPolling();
                REX::INFO("[Follower] roster source -> {}", native ? "native" : "Papyrus");
                m_nativeFollowers = native.has_value();
            }
            if (native) ObserveFollowers(std::move(native), nowSeconds);
            else RefreshFollowingActors(nowSeconds);
        }

        if (m_nativeFollowers && !kTestHooks) return;
        const auto token = m_followers.Poll(nowSeconds);
        if (!token) return;
        if (!DispatchStatic("SuitProtocolFollowers", "Poll", *token)) {
            if (m_nativeFollowers) m_followers.Unsent(*token, nowSeconds);
            else m_followers.Undeliverable(*token, nowSeconds);
        }
        if (m_followers.TakeSilentWarning() && !m_nativeFollowers) {
            REX::WARN("[Follower] SuitProtocolFollowers.Poll failed or went unanswered {} times in a row; companion helmets stay off "
                "until it replies. Scripts/SuitProtocol*.pex may be missing or older than this DLL, or Papyrus may be overloaded",
                FollowerDiscovery::kSilentPolls);
        }
    }

    // Evidence for retiring the Papyrus adapter: each distinct agreement or
    // disagreement is logged once. A Papyrus reply describes the roster a few
    // frames earlier, so one disagreement right after a follow, wait or
    // dismiss command is expected; a lasting one is not.
    void RuntimeService::CrossCheckFollower(const FollowerReport& report)
    {
        FollowerMembers confirmed;
        const auto native = FollowerRoster::Read(confirmed);
        if (!native) return;
        const auto key = std::pair{ *native, report.members };
        if (m_loggedFollowerCheck == key) return;
        m_loggedFollowerCheck = key;
        if (native == report.members) REX::INFO("[FollowerCheck] native roster agrees with Papyrus: {} members", native->size());
        else REX::WARN("[FollowerCheck] native roster differs from Papyrus: native={} Papyrus={}",
            native->size(), report.members ? std::to_string(report.members->size()) : "unavailable");
    }

    void RuntimeService::RefreshEquipmentActors()
    {
        auto actors = m_followingActors;
        for (const auto& [id, session] : m_companions) actors.insert(id);
        m_equipmentActors.store(actors.empty() ? nullptr :
            std::make_shared<const std::set<std::uint32_t>>(std::move(actors)), std::memory_order_release);
    }

    void RuntimeService::ObserveFollowers(FollowerSnapshot members, double now)
    {
        m_testHooks.FilterFollowers(members, now);
        m_followers.Observe(std::move(members), now);
        RefreshFollowingActors(now);
    }

    void RuntimeService::RefreshFollowingActors(double now)
    {
        const auto* current = m_followers.Members(now);
        const auto& confirmed = m_followers.Confirmed(now);
        if (!current && confirmed.empty()) return;
        if (m_followerWatch.RepairActors(current ? *current : confirmed, now))
            m_followerWatchToken.store(0, std::memory_order_release);
        auto following = current ? std::set<std::uint32_t>{} : m_followingActors;
        if (current) for (const auto& [id, state] : *current)
            if (state == FollowerState::Following) following.insert(id);
        for (const auto& [id, state] : confirmed) {
            if (state == FollowerState::Following) following.insert(id);
            else following.erase(id);
        }
        if (following != m_followingActors) {
            std::erase_if(m_suppressedCompanions, [&](auto id) {
                return following.contains(id) != m_followingActors.contains(id);
            });
            m_followingActors = std::move(following);
            m_nextCompanionBindAt = 0;
            RefreshEquipmentActors();
        }
    }

    // Compares a Papyrus departure reply with the native answer to the same
    // query. The player keeps moving while the reply is queued, so a single
    // disagreement at the edge of the doorway's line of sight is expected; a
    // repeated one is not. Each distinct outcome per door is logged once.
    void RuntimeService::CrossCheckDeparture(const DepartureReport& report)
    {
        const auto& native = m_nativeDepartureAnswer;
        if (!native || native->token != report.token || native->cell != report.cell || native->door != report.door) return;
        const auto key = std::tuple{ report.door, native->accessible, report.accessible };
        if (m_loggedDepartureCheck == key) return;
        m_loggedDepartureCheck = key;
        if (native->accessible == report.accessible) {
            REX::INFO("[DepartureCheck] native door check agrees with Papyrus: door={:08X} accessible={}", report.door,
                report.accessible);
        } else {
            REX::WARN("[DepartureCheck] native door check accessible={} disagrees with Papyrus accessible={} (door={:08X})",
                native->accessible, report.accessible, report.door);
        }
    }

    // Compares a Papyrus airlock reply with the native snapshot for the same
    // query. Doors keep moving while the reply is queued, so one disagreement
    // during a door's opening or closing is expected; a lasting one is not.
    // Each distinct pair of snapshots is logged once.
    void RuntimeService::CrossCheckAirlock(const AirlockReport& report)
    {
        const auto& native = m_nativeAirlockAnswer;
        if (!native || native->token != report.token || native->cell != report.cell) return;
        const auto key = std::pair{ native->sample, report.sample };
        if (m_loggedAirlockCheck == key) return;
        m_loggedAirlockCheck = key;
        const auto describe = [](const AirlockSnapshot& sample) {
            return std::format("chamber={:08X} outer={:08X} inner={} outerState={} occupied={} companions={}", sample.volume,
                sample.outsideDoor, sample.insideState, sample.outsideState, sample.inChamber, sample.companions.size());
        };
        if (native->sample == report.sample) {
            REX::INFO("[AirlockCheck] native chamber check agrees with Papyrus: {}", describe(report.sample));
        } else {
            REX::WARN("[AirlockCheck] native chamber check {} disagrees with Papyrus {}", describe(native->sample),
                describe(report.sample));
        }
    }

    void RuntimeService::TickCompanion(double nowSeconds, bool loading, bool animationAvailable, const Status& player)
    {
        FrameProfiler::TestScope scope{ PerfZone::CompanionTick };
        const bool enabled = m_settings.companionEnabled;
        if (loading) {
            m_followers.Reset();
            m_nextNativeFollowerAt = 0.0; // Read the roster on the first frame back.
        } else if (enabled) PollFollower(nowSeconds);
        if (!loading && nowSeconds >= m_nextCompanionBindAt) {
            m_nextCompanionBindAt = nowSeconds + 1.0;
            // Restore ownership even for dismissed or distant actors. Their cleanup
            // can wait for 3D while unrelated followers enroll and animate.
            const auto saved = PresentationPersistence::Companions();
            for (const auto& [id, state] : saved) BindCompanion(id, true, state.automatic);
            if (enabled) {
                for (const auto id : m_followingActors)
                    if (!saved.contains(id) && !m_suppressedCompanions.contains(id) &&
                        m_followers.StateFor(id, nowSeconds) == FollowerState::Following) BindCompanion(id, false, true);
            }
        }
        for (auto it = m_companions.begin(); it != m_companions.end();) {
            const auto& [id, session] = *it;
            const auto state = m_followers.StateFor(id, nowSeconds);
            const bool awaitingActor = session->AwaitingRoster(nowSeconds, enabled, loading, state);
            if (session->Automatic() && !loading && !awaitingActor && (!enabled || state != FollowerState::Following)) {
                session->RequestRelease(enabled && state == FollowerState::Unavailable ?
                    CompanionReleaseReason::RosterUnavailable : CompanionReleaseReason::SelectionChanged);
            }
            const auto anticipatedCell = m_departure.Active(nowSeconds) ? m_departure.Cell() :
                m_airlock.Active(nowSeconds) && std::ranges::contains(m_airlock.Companions(), id) ? m_airlock.Cell() : 0;
            session->Tick(nowSeconds, loading || awaitingActor, animationAvailable,
                m_companionStagger, anticipatedCell, state, player, m_frameManualCommand);
            if (session->ReleaseComplete()) {
                if (session->SuppressedActorAfterRelease()) m_suppressedCompanions.insert(id);
                m_variation.Forget(id);
                it = m_companions.erase(it);
                RefreshEquipmentActors();
            } else ++it;
        }
    }

    void RuntimeService::ExecuteReconciliation(ReconcileOrigin origin)
    {
        m_runtime->InvalidateEquippedHelmet();
        REX::INFO("[Command] {}", origin == ReconcileOrigin::Load ? "LoadReconciliation" : "ForceReconciliation");
        m_protocol->Reconcile();
        m_departure.Reset();
        m_airlock.Reset();
        m_cockpitTransit.Reset();
        ResetEnvironmentEvidence();
        ForgetVanillaDecision();
        m_activity.Reset();
        // Reconciliation adopts the observed visual state, so a vanilla
        // breathable-hide that was already in effect never produces the
        // observed != stable edge. Confirm it on the next stable tick.
        m_confirmEnvironmentFromAdoption = true;
    }

    void RuntimeService::HandleEquipmentChange(const EquipmentCommand& command)
    {
        m_runtime->InvalidateEquippedHelmet();
        if (command.equipped && RE::TESForm::LookupByID<RE::TESObjectWEAP>(command.formID)) {
            REX::INFO("[Runtime] player equipped weapon {:08X}; interrupting helmet presentation", command.formID);
            m_protocol->Interrupt(InterruptReason::EquipmentChanged, false);
            return;
        }
        if (!RE::TESForm::LookupByID<RE::TESObjectARMO>(command.formID)) return;
        const auto equippedHelmet = m_runtime->EquippedHelmetForm();
        if (command.formID == equippedHelmet || (!command.equipped && equippedHelmet == 0)) {
            REX::INFO("[Runtime] player helmet equipment changed {:08X}; reconciling", command.formID);
            m_runtime->DestroyProxy(); // Same-form instances may carry different material swaps.
            ExecuteReconciliation(ReconcileOrigin::Forced);
        }
    }

    void RuntimeService::HandleActivation(const ActivationCommand& command, double nowSeconds)
    {
        m_departure.Activate(m_evidence.Identity().cellFormID, command.formID, nowSeconds);
        if (m_settings.mode == BehaviorMode::Automatic && m_runtime->InSafeAirlockInterior()) {
            auto* reference = RE::TESForm::LookupByID<RE::TESObjectREFR>(command.formID);
            auto* player = RE::PlayerCharacter::GetSingleton();
            const auto base = reference ? reference->GetBaseObject() : nullptr;
            if (base && base->Is(RE::FormType::kDOOR) && player &&
                player->data.location.GetSquaredDistance(reference->data.location) <= 144.0F) {
                if (const auto query = m_airlock.Activate(m_evidence.Identity().cellFormID, command.formID, true, nowSeconds)) QueryAirlock(*query);
            }
        }
        const auto status = m_protocol->GetStatus();
        if (m_settings.mode != BehaviorMode::Automatic || status.active || status.stable != TargetState::Sealed || !status.pending ||
            status.pending->target != TargetState::Unsealed || !IsAutomaticRequest(*status.pending)) return;

        auto* door = RE::TESForm::LookupByID<RE::TESObjectREFR>(command.formID);
        const auto base = door ? door->GetBaseObject() : nullptr;
        const auto* extras = door ? door->extraDataList.get() : nullptr;
        const auto cell = m_evidence.Identity().cellFormID;
        if (!base || !base->Is(RE::FormType::kDOOR) || !extras || !extras->HasType(RE::ExtraDataType::kTeleport) || !door->parentCell ||
            door->parentCell->formID != cell) return;
        const auto* lock = extras->GetByType<RE::ExtraLock>();
        if (lock && lock->lock && lock->lock->IsLocked()) return;

        m_doorTransit.Begin(cell, nowSeconds);
        REX::INFO("[Automatic] load door {:08X} departing cell {:08X}; holding pending removal", command.formID, cell);
    }

    // Scan the current cell's loaded references on Animation's frame drain.
    // Keep only scalar identity/range; no reference survives the cell read lock.
    RuntimeService::DepartureSighting RuntimeService::DepartureTarget() const
    {
        constexpr float kNominationMetres{ 6.0F };
        auto* player = RE::PlayerCharacter::GetSingleton();
        auto* cell = player ? player->parentCell : nullptr;
        if (!cell || !cell->IsInterior()) return {};
        FrameProfiler::Scope scope{ PerfZone::DepartureScan };
        DepartureSighting nearest{}, current{};
        const auto origin = player->data.location;
        std::uint64_t references{}, bases{};
        Util::ForEachLoadedCellReference(cell, [&](const RE::NiPointer<RE::TESObjectREFR>& door) {
            if constexpr (kTestHooks) ++references;
            // Most references in a populated interior cannot be nominated.
            // Reject them before GetBaseObject's owning NiPointer copy (and
            // its atomic refcount traffic). Keep nearby bases retained, and
            // re-read every reference on every scan: doors can move/unlock.
            if (door->parentCell != cell) return RE::BSContainer::ForEachResult::kContinue;
            const auto& location = door->data.location;
            const std::array offset{ location.x - origin.x, location.y - origin.y, location.z - origin.z };
            const float squared = offset[0] * offset[0] + offset[1] * offset[1] + offset[2] * offset[2];
            if (!(squared <= kNominationMetres * kNominationMetres)) return RE::BSContainer::ForEachResult::kContinue;
            if constexpr (kTestHooks) ++bases;
            const auto base = door->GetBaseObject();
            if (!base || !base->Is(RE::FormType::kDOOR) || door->IsDeleted() || door->IsDisabled())
                return RE::BSContainer::ForEachResult::kContinue;
            const auto* extras = door->extraDataList.get();
            if (!extras || !extras->HasType(RE::ExtraDataType::kTeleport)) return RE::BSContainer::ForEachResult::kContinue;
            const auto* lock = extras->GetByType<RE::ExtraLock>();
            if (lock && lock->lock && lock->lock->IsLocked()) return RE::BSContainer::ForEachResult::kContinue;
            const DepartureSighting candidate{ door->formID, std::sqrt(squared), offset };
            if (!nearest.door || candidate.metres < nearest.metres) nearest = candidate;
            if (candidate.door == m_departure.Door()) current = candidate;
            return RE::BSContainer::ForEachResult::kContinue;
        });
        if constexpr (kTestHooks) FrameProfiler::Get().CountDepartureScan(references, bases);
        // Avoid switching back and forth between adjacent doors at equal range.
        return current.door && current.metres <= nearest.metres + 0.5F ? current : nearest;
    }

    // A player standing still cannot earn an approach and cannot bring a new
    // door into range, so re-measure the last scan's door instead of walking
    // every loaded reference. Rescan after movement, and once a second for
    // doors that lock, disable or disappear while the player waits.
    RuntimeService::DepartureSighting RuntimeService::SightDeparture(double nowSeconds)
    {
        constexpr float kStillMetres{ 0.05F };
        auto* player = RE::PlayerCharacter::GetSingleton();
        if (!player) return {};
        const auto& location = player->data.location;
        const std::array position{ location.x, location.y, location.z };
        const auto cell = player->parentCell ? player->parentCell->formID : 0;
        auto& scan = m_departureScan;
        const std::array moved{ position[0] - scan.origin[0], position[1] - scan.origin[1], position[2] - scan.origin[2] };
        if (cell && cell == scan.cell && nowSeconds < scan.refreshAt && std::hypot(moved[0], moved[1], moved[2]) < kStillMetres) {
            auto sighting = scan.sighting;
            if (!sighting.door) return sighting;
            for (std::size_t axis = 0; axis < 3; ++axis) sighting.toDoor[axis] -= moved[axis];
            sighting.metres = std::hypot(sighting.toDoor[0], sighting.toDoor[1], sighting.toDoor[2]);
            return sighting;
        }
        scan = { cell, position, DepartureTarget(), nowSeconds + 1.0 };
        return scan.sighting;
    }


    void RuntimeService::ObserveDeparture(double nowSeconds, bool loading)
    {
        if (loading || m_settings.mode != BehaviorMode::Automatic || !m_runtime->CanHideHelmet()) {
            m_departure.Reset();
            m_nextDepartureScanAt = 0.0;
            m_departureScan = {};
            return;
        }
        const auto sourceCell = m_evidence.Identity().cellFormID;
        if (nowSeconds >= m_nextDepartureScanAt || sourceCell != m_departure.Cell()) {
            m_nextDepartureScanAt = nowSeconds + 0.2;
            const auto sighting = SightDeparture(nowSeconds);
            m_departure.Observe(sourceCell, sighting.door, sighting.toDoor, nowSeconds);
        }
        const auto token = m_departure.Poll(nowSeconds);
        if (!token) return;
        const auto cell = m_departure.Cell(), door = m_departure.Door();
        const auto native = DepartureAccess::Accessible(cell, door);
        if (native.has_value() != m_nativeDeparture) {
            REX::INFO("[Departure] door check source -> {}", native ? "native" : "Papyrus");
            m_nativeDeparture = native.has_value();
        }
        if (native) {
            DepartureReport answer{ *token, cell, door, *native, true };
            if constexpr (kTestHooks) m_nativeDepartureAnswer = answer;
            Handle(answer, CommandContext{ false, nowSeconds });
            if constexpr (!kTestHooks) return;
        }
        const bool sent = DispatchStatic("SuitProtocolDeparture", "Poll", *token, cell, door);
        if (!sent && !native) m_departure.Complete(*token, cell, door, 0, EnvironmentClass::Unknown, nowSeconds);
    }

    void RuntimeService::QueryAirlock(const AirlockCycle::Query& query)
    {
        if (query.activation) REX::INFO("[Airlock] checking activation {:08X} in cell {:08X}", query.activation, query.cell);
        std::vector<std::uint32_t> companions;
        for (const auto& [id, session] : m_companions) companions.push_back(id);
        const auto native = AirlockAccess::Read(query.cell, query.activation, query.volume, companions);
        if (native.has_value() != m_nativeAirlock) {
            REX::INFO("[Airlock] chamber check source -> {}", native ? "native" : "Papyrus");
            m_nativeAirlock = native.has_value();
        }
        if (native) {
            AirlockReport answer{ query.token, query.cell, *native, true };
            if constexpr (kTestHooks) m_nativeAirlockAnswer = answer;
            Handle(answer, CommandContext{ false, NowSeconds() });
            if constexpr (!kTestHooks) return;
        }
        const bool sent = DispatchStatic("SuitProtocolAirlock", "Poll", query.token, query.cell, query.activation, query.volume, companions);
        if (!sent && !native) m_airlock.Complete(query.token, query.cell, {}, EnvironmentClass::Unknown, false, false, NowSeconds());
    }

    void RuntimeService::ObserveCockpit(double nowSeconds, bool loading)
    {
        const bool enabled = !loading && m_settings.mode == BehaviorMode::Automatic;
        // Only this thread writes the sample, so an already-cleared one needs
        // no lock: outside the takeoff menu this runs every frame, and Papyrus
        // replies and engine events enqueue under the same lock.
        const auto clearSample = [this]() {
            if (!m_cockpitSampleEpoch && !m_nextCockpitProbeAt) return;
            std::scoped_lock lock{ m_commandLock };
            m_cockpitSample = {};
            m_cockpitSampleEpoch = 0;
            m_nextCockpitProbeAt = 0.0;
        };
        if (!enabled) {
            m_cockpitTransit.Reset();
            clearSample();
            return;
        }
        auto* player = RE::PlayerCharacter::GetSingleton();
        const auto* middle = player && player->currentProcess ? player->currentProcess->middleHigh : nullptr;
        auto* ui = RE::UI::GetSingleton();
        const bool seated = middle && (middle->currentFurniture || middle->occupiedFurniture);
        static const RE::BSFixedString takeoffMenu{ "TakeoffMenu" };
        if (!seated || !ui || !ui->IsMenuOpen(takeoffMenu)) {
            clearSample();
            return;
        }
        if (nowSeconds < m_nextCockpitProbeAt) return;
        m_nextCockpitProbeAt = nowSeconds + 0.2;
        const auto epoch = m_commandEpoch.load(std::memory_order_acquire);
        const auto destination = m_runtime->ProbeCockpitDestination();
        const auto identity = m_runtime->ReadEnvironmentIdentity();
        std::scoped_lock lock{ m_commandLock };
        m_cockpitSample = { identity.cellFormID, identity.shipFormID, destination.door, destination.cell,
            destination.environment, nowSeconds };
        m_cockpitSampleEpoch = epoch;
    }

    void RuntimeService::UpdateDeparture(double nowSeconds)
    {
        const bool active = m_settings.mode == BehaviorMode::Automatic &&
            (m_departure.Active(nowSeconds) || m_airlock.Active(nowSeconds) ||
                m_cockpitTransit.Waiting(m_evidence.Identity().cellFormID, nowSeconds));
        if (!UpdateActorAnticipation(*m_protocol, m_anticipatingDeparture, active)) return;
        REX::INFO("[Departure] player anticipation {}", active ? "started" : "released");
    }

    // Automatic mode's trigger: vanilla's preference plus environment rules, performed as
    // motion. Also supplies the weakest breathable evidence.
    void RuntimeService::ObserveVanillaPresentation(ActorFrame& frame, const Status& status)
    {
        if (status.active) return; // Scene cues own visibility during motion.
        const auto policy = m_runtime->VanillaSealed();
        if (!policy) return;
        const auto observed = TargetFor(*policy);
        if (observed == status.stable && std::exchange(m_confirmEnvironmentFromAdoption, false) && !IsSealed(observed)) {
            m_evidence.SetVanillaBreathableEvidence(true);
            ReclassifyEnvironment();
            REX::INFO("[Policy] reconciled vanilla hide state supplied breathable evidence");
        }

        const auto edge = frame.ObserveVanilla(m_vanilla, observed);
        if (edge == VanillaEdge::None) return;
        m_confirmEnvironmentFromAdoption = false;
        m_evidence.SetVanillaBreathableEvidence(!IsSealed(observed));
        ReclassifyEnvironment();
        // Vanilla may rewrite its decision every frame; report that once.
        if (edge == VanillaEdge::Decision || !m_vanillaReassertLogged) {
            REX::INFO("[Policy] vanilla {} {}; performing it as automatic motion", edge == VanillaEdge::Decision ? "decided" : "reasserted",
                EnumName(observed, kTargetNames));
        }
        m_vanillaReassertLogged = edge == VanillaEdge::Reasserted;
    }

    void RuntimeService::ForgetVanillaDecision()
    {
        m_vanilla.Forget();
        m_motion.Reset();
        m_doorTransit.Reset();
    }

    // Every reason automatic motion should wait, in DESIGN.md order. An
    // unfitted helmet comes first: waiting cannot fix it, so the protocol
    // yields to the instant swap at once.
    DeferralReason RuntimeService::ReadAutomaticDeferral(std::optional<InterruptReason> blocker, double nowSeconds)
    {
        if (m_doorTransit.Waiting(m_evidence.Identity().cellFormID, nowSeconds)) return DeferralReason::Loading;
        if (blocker == InterruptReason::Loading) return DeferralReason::Loading;
        if (!m_runtime->EquippedHelmetFitted()) return DeferralReason::NoFittedProfile;
        return AutomaticDeferral(blocker, m_activity, m_motion, *m_runtime, nowSeconds);
    }

    void RuntimeService::LogDeferral(DeferralReason deferral, bool pending)
    {
        if (deferral == m_loggedDeferral) return;
        if (deferral != DeferralReason::None) REX::INFO("[Automatic] motion waiting for a clean moment: {}", EnumName(deferral, kDeferralNames));
        else if (pending) REX::INFO("[Automatic] clean moment after {}", EnumName(m_loggedDeferral, kDeferralNames));
        m_loggedDeferral = deferral;
    }

    void RuntimeService::ApplyEnvironmentClassification(const EnvironmentClassification& classification)
    {
        const bool environmentChanged = m_environmentClass != classification.environment;
        if (!environmentChanged && m_environmentSource == classification.source) return;
        m_environmentClass = classification.environment;
        m_environmentSource = classification.source;
        m_protocol->SetEnvironment(m_environmentClass);
        REX::INFO("[Environment] classification -> {} source={}", EnumName(m_environmentClass, kEnvironmentNames),
            EnumName(m_environmentSource, kEnvironmentSourceNames));
        if (!environmentChanged || !IsExposed(m_environmentClass)) return;

        // Both modes mirror the vanilla rule as an exposure request, so the
        // equip plays on the exposed side, defers, or falls back to the
        // instant swap. The real helmet is equipped throughout, so this is
        // presentation only. In Automatic mode it also backstops a vanilla
        // show that the committed write-back masked, and merges with the
        // observed decision.
        m_protocol->Submit(Request{ .target = TargetState::Sealed, .kind = RequestKind::Exposure });
    }

    void RuntimeService::UpdateEnvironmentProbe(const EnvironmentProbe& probe, bool identityChanged)
    {
        if (identityChanged) {
            if (const auto& previous = m_evidence.Identity(); previous != EnvironmentIdentity{}) {
                REX::INFO("[Environment] identity changed cell {:08X}->{:08X} location {:08X}->{:08X} ship {:08X}->{:08X}; invalidating prior evidence",
                    previous.cellFormID, probe.identity.cellFormID, previous.locationFormID, probe.identity.locationFormID, previous.shipFormID,
                    probe.identity.shipFormID);
            }
            // Vanilla re-decides on area changes, possibly with the value the
            // committed write-back already holds; that write is invisible.
            m_vanilla.Forget();
        }
        m_evidence.UpdateProbe(probe, identityChanged);
        ReclassifyEnvironment();
    }

    void RuntimeService::ResetEnvironmentEvidence()
    {
        m_evidence.Reset();
        ApplyEnvironmentClassification({});
    }

    void RuntimeService::OnSceneEvent(const OSF::API::OSFSceneEvent* event, void* context)
    {
        if (!event || event->size < sizeof(OSF::API::OSFSceneEvent) || !context) return;
        auto& self = *static_cast<RuntimeService*>(context);
        try {
            std::scoped_lock lock{ self.m_protocolLock };
            if (self.m_worldResetPending.load(std::memory_order_acquire) || !HasPlayerWorld()) return;
            if (self.m_protocol && !self.m_needsReconcile && self.m_runtime->HandleHelmetSceneEvent(*event, self.m_needsReconcile)) {
                if (event->eventType == OSF::API::SceneEventType::kCue) self.m_protocol->OnCue(event->sceneHandle, event->cue ? event->cue : "");
                else if (event->eventType == OSF::API::SceneEventType::kSceneEnd) {
                    self.m_protocol->OnSceneEnd(event->sceneHandle, self.m_testHooks.SceneSucceeded(event->sceneHandle, event->result));
                }
            }
            if (event->actor) {
                const auto it = self.m_companions.find(event->actor->formID);
                if (it != self.m_companions.end()) it->second->OnSceneEvent(*event);
            } else {
                // Actor-less end events are matched by each session's owned scene handle.
                for (auto& [id, session] : self.m_companions) session->OnSceneEvent(*event);
            }
        } catch (...) {
            REX::ERROR("[Runtime] helmet scene callback failed");
        }
    }

    void RuntimeService::LogProtocolDiagnostics()
    {
        const double nowSeconds = NowSeconds();
        const auto status = m_protocol->GetStatus();
        const auto blocker = m_runtime->TransitionBlocker(status.OwnedSceneHandle());
        if (blocker == InterruptReason::Menu) m_protocolDiagnosticsFollowup = true;

        REX::INFO("[ProtocolDump] state phase={} stable={} desired={} visual={} environment={} source={} mode={} override={} active={} "
            "helmetHold={} holdHandle={} dialogueHeld={}", EnumName(status.phase, kPhaseNames), EnumName(status.stable, kTargetNames),
            EnumName(status.desired, kTargetNames), EnumName(TargetFor(m_runtime->VisualSealed()), kTargetNames),
            EnumName(m_environmentClass, kEnvironmentNames), EnumName(m_environmentSource, kEnvironmentSourceNames),
            EnumName(m_settings.mode, kModeNames), status.manualOverride ? EnumName(*status.manualOverride, kTargetNames) : "NONE",
            status.active.has_value(), status.holdingHelmet, status.helmetHoldSceneHandle, status.dialogueHeld);
        for (const auto& [label, request] : { std::pair{ "active", &status.active }, std::pair{ "pending", &status.pending } }) {
            if (!*request) {
                REX::INFO("[ProtocolDump] {}=NONE", label);
                continue;
            }
            REX::INFO("[ProtocolDump] {} target={} kind={} instant={}", label, EnumName((*request)->target, kTargetNames),
                EnumName((*request)->kind, kRequestKindNames), (*request)->instant);
        }
        if (status.active) REX::INFO("[ProtocolDump] active handle={} committed={}", status.sceneHandle, status.committed);

        const auto intent = m_vanilla.Intent();
        const auto sighting = DepartureTarget();
        REX::INFO("[AirlockDump] chamber={:08X} outer={:08X} cell={:08X} active={} progress={} companions={} safeInside={}",
            m_airlock.Volume(), m_airlock.OutsideDoor(), m_airlock.Cell(), m_airlock.Active(nowSeconds), m_airlock.Progress(),
            m_airlock.Companions().size(), m_runtime->InSafeAirlockInterior());
        for (const auto id : m_airlock.Companions()) REX::INFO("[AirlockDump] companion={:08X}", id);
        REX::INFO("[DepartureDump] nearby={:08X} range={:.2f}m door={:08X} source={:08X} destination={:08X} armed={} active={}",
            sighting.door, sighting.metres, m_departure.Door(),
            m_departure.Cell(), m_departure.Destination(), m_departure.Armed(), m_departure.Active(nowSeconds));
        constexpr ProtocolConfig timing{};
        REX::INFO("[ProtocolDump] availability={} blocker={} loading={} animation={} safeDwell={:.2f}s cooldown={:.2f}s "
            "combat={} combatHoldUntil={:.3f} adoptionCheck={}", blocker ? "BLOCKED" : "AVAILABLE",
            blocker ? EnumName(*blocker, kInterruptReasonNames) : "NONE", m_runtime->IsLoading(), m_runtime->AnimationAvailable(),
            timing.safeDwellSeconds, timing.transitionCooldownSeconds,
            m_activity.InCombat(), m_activity.HoldUntil(), m_confirmEnvironmentFromAdoption);
        REX::INFO("[ProtocolDump] automatic vanillaIntent={} deferral={} timeout={:.2f}s fallbacks={} fitted={} speed={:.2f}m/s vertical={:.2f}m/s",
            intent ? EnumName(*intent, kTargetNames) : "UNKNOWN", EnumName(ReadAutomaticDeferral(blocker, nowSeconds), kDeferralNames),
            timing.deferralTimeoutSeconds, status.automaticFallbacks, m_runtime->EquippedHelmetFitted(), m_motion.HorizontalSpeed(),
            m_motion.VerticalSpeed());
        if (m_evidence.HaveProbe()) m_runtime->LogEnvironmentDiagnostics(m_evidence.Probe());
        else REX::INFO("[EnvironmentProbe] no sample available");
    }

    void RuntimeService::LogPerfDiagnostics()
    {
        for (const auto& line : FrameProfiler::Get().SummaryLines()) REX::INFO("[Perf] {}", line);
        m_perfResetPending = true;
    }

    RE::BSEventNotifyControl RuntimeService::ProcessEvent(const RE::TakeoffMenu_ExitShip&, RE::BSTEventSource<RE::TakeoffMenu_ExitShip>*)
    {
        // UI events may arrive off-thread. Copy only already-published scalars;
        // never query the ship, inspect menus, or write presentation here.
        std::scoped_lock lock{ m_commandLock };
        if (m_worldCommandsOpen && !m_initFailed)
            m_commands.push_back({ CockpitExitCommand{ m_cockpitSample, NowSeconds() }, m_cockpitSampleEpoch });
        return RE::BSEventNotifyControl::kContinue;
    }

    RE::BSEventNotifyControl RuntimeService::ProcessEvent(const RE::TESLoadGameEvent&, RE::BSTEventSource<RE::TESLoadGameEvent>*)
    {
        Enqueue(ReconcileCommand{ ReconcileOrigin::Load });
        return RE::BSEventNotifyControl::kContinue;
    }

    RE::BSEventNotifyControl RuntimeService::ProcessEvent(const RE::TESEquipEvent& event, RE::BSTEventSource<RE::TESEquipEvent>*)
    {
        // Equipment events can arrive on workers. Resolve forms and inspect
        // the player's inventory only when the frame drain consumes this copy.
        const auto* actor = event.actor.get();
        const auto actorID = actor ? actor->formID : 0;
        if (actorID != 0x14) {
            const auto members = m_equipmentActors.load(std::memory_order_acquire);
            if (!members || !members->contains(actorID)) return RE::BSEventNotifyControl::kContinue;
        }
        Enqueue(EquipmentCommand{ actorID, event.baseObject, event.equipped });
        return RE::BSEventNotifyControl::kContinue;
    }

    RE::BSEventNotifyControl RuntimeService::ProcessEvent(const RE::TESActorActivatedRefEvent& event, RE::BSTEventSource<RE::TESActorActivatedRefEvent>*)
    {
        // Resolve the door and inspect its extras only on the frame drain.
        if (event.actor.get() == RE::PlayerCharacter::GetSingleton() && event.target) Enqueue(ActivationCommand{ event.target->GetFormID() });
        return RE::BSEventNotifyControl::kContinue;
    }
}
