#include "RuntimeService.h"

#include "Integration/OSFEngineAPI.h"
#include "Integration/PresentationPersistence.h"
#include "Integration/CockpitExit.h"
#include "RE/M/Main.h"
#include "Util/FrameProfiler.h"

#include <array>
#include <memory>

namespace SuitProtocol
{
    namespace
    {
        // Decompression matters most while the helmet is open. Poll that state
        // aggressively while retaining the cheaper sealed cadence.
        constexpr std::uint16_t kUnsealedEnvironmentProbePollFrames{ 3 };
        constexpr std::uint16_t kSealedEnvironmentProbePollFrames{ 15 };

        template <class Enum, std::size_t Size>
        const char* EnumName(Enum value, const std::array<const char*, Size>& names)
        {
            const auto index = static_cast<std::size_t>(value);
            return index < names.size() ? names[index] : "INVALID";
        }

        constexpr std::array kTargetNames{ "UNSEALED", "SEALED" };
        constexpr std::array kEnvironmentNames{ "UNKNOWN", "BREATHABLE", "EXPOSED" };
        constexpr std::array kEnvironmentSourceNames{ "UNKNOWN", "EXPLICIT", "NOT_SEALED_KEYWORD", "PLANET_ATMOSPHERE", "VANILLA_POLICY", "AIRLOCK_INTERIOR" };
        constexpr std::array kModeNames{ "AUTOMATIC", "MANUAL" };
        constexpr std::array kDeferralNames{ "NONE", "COMBAT", "WEAPON_DRAWN", "SPRINTING", "AIRBORNE", "SWIMMING", "MENU", "LOADING",
            "DIALOGUE", "FURNITURE", "SCRIPTED_SCENE", "EXTERNAL_SCENE", "NO_FITTED_PROFILE" };
        constexpr std::array kPhaseNames{ "UNSEALED", "SEALING", "SEALED", "UNSEALING", "RECONCILING" };
        constexpr std::array kRequestReasonNames{ "UNSAFE_ENVIRONMENT", "MANUAL", "COMBAT", "EXTERNAL_POLICY", "AUTOMATIC_SAFE_AREA",
            "COSMETIC", "ANTICIPATED_EXPOSURE" };
        constexpr std::array kStyleNames{ "FULL", "QUICK", "INSTANT", "ADAPTIVE" };
        constexpr std::array kInterruptReasonNames{ "MOVEMENT", "HIT", "COMBAT", "WEAPON_DRAWN", "CELL_CHANGED", "EQUIPMENT_CHANGED",
            "LOADING", "EXTERNAL_SCENE", "MENU", "DIALOGUE", "FURNITURE" };

        double NowSeconds()
        {
            return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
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

    RuntimeService& RuntimeService::Get()
    {
        // Settings and Animation callbacks retain this process-lifetime service.
        static auto* service = new RuntimeService;
        return *service;
    }

    bool RuntimeService::Initialize()
    {
        if (m_tickInstalled) return true;
        if (!m_gameVersionVerified) {
            REX::ERROR("[Runtime] unsupported game version; Suit Protocol is disabled");
            return false;
        }
        const auto* tasks = SFSE::GetTaskInterface();
        const auto* engine = OSF::API::RequestEngineAPI();
        if (!tasks || tasks->Version() < SFSE::TaskInterface::kVersion || !engine) {
            REX::ERROR("[Runtime] SFSE tasks and OSF Animation 1.5 Engine API 3.0 are required");
            return false;
        }
        if (!PresentationPersistence::Register()) {
            REX::ERROR("[Runtime] OSF per-save persistence required for cosmetic ownership");
            return false;
        }
        m_engineEventToken = engine->Subscribe([](OSF::API::EngineEvent event, void* context) {
            if (event != OSF::API::EngineEvent::WorldReset) return;
            auto& self = *static_cast<RuntimeService*>(context);
            self.m_environmentReportsAccepted.store(false, std::memory_order_release);
            self.m_commandEpoch.fetch_add(1, std::memory_order_acq_rel);
            self.m_worldResetPending.store(true, std::memory_order_release);
        }, this);
        if (!m_engineEventToken) {
            REX::ERROR("[Runtime] Animation world-reset subscription failed");
            return false;
        }
        static FrameTickTask frameTickTask{ engine };
        tasks->AddPermanentTask(&frameTickTask);
        m_tickInstalled = true;
        REX::INFO("[Runtime] helmet processing scheduled through OSF Animation's frame service");
        return true;
    }

    bool RuntimeService::InitializeOnFrame()
    {
        std::scoped_lock lock{ m_protocolLock };
        m_settings = LoadSettings(std::filesystem::path("Data") / "SFSE" / "Plugins" / "SuitProtocol" / "settings.json");
        m_runtime = std::make_unique<StarfieldRuntime>(m_settings, m_gameVersionVerified);
        if (!m_runtime->Initialize()) return false;
        m_protocol = std::make_unique<Protocol>(*m_runtime, m_settings.protocol);

        // Reverified on installed 1.16.244: ID 838217 is the source object at
        // RVA 5977888, whose vtable is RVA 4B98800. CommonLib's getter is unmapped.
        static const REL::Relocation<RE::BSTEventSource<RE::TESActorActivatedRefEvent>*> activationSource{ REL::ID(838217) };
        if (*reinterpret_cast<const std::uintptr_t*>(activationSource.get()) != REL::Offset(0x4B98800).address()) {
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
        if (m_initFailed) return;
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

    Status RuntimeService::GetStatus() const
    {
        std::scoped_lock lock{ m_protocolLock };
        return m_protocol ? m_protocol->GetStatus() : Status{};
    }

    void RuntimeService::QueueCompanion(CompanionAction action, std::uint32_t actor, bool sealed)
    {
        Enqueue(CompanionCommand{ action, actor, sealed });
    }

    void RuntimeService::Tick()
    {
        if (EngineMutationBlocked()) {
            m_environmentReportsAccepted.store(false, std::memory_order_release);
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

        const auto sample = SampleFrame();
        const bool loading = sample.loading;
        m_environmentReportsAccepted.store(!loading, std::memory_order_release);
        TrackLifecycle(loading);
        const auto commandEpoch = m_commandEpoch.load(std::memory_order_acquire);

        std::scoped_lock lock{ m_protocolLock };
        if (m_worldResetPending.exchange(false, std::memory_order_acq_rel)) ResetWorld();
        if (m_needsReconcile && !loading) {
            ExecuteReconciliation(ReconcileOrigin::Load);
            m_needsReconcile = false;
        }
        // Advance the report generation on every loading frame, even when no
        // cached evidence exists, so delayed pre-load enqueues go stale.
        if (loading) ResetEnvironmentEvidence();
        else if (sample.probe) UpdateEnvironmentProbe(*sample.probe, sample.identityChanged);
#ifdef SUIT_PROTOCOL_TEST_HOOKS
        TickApproachTest(nowSeconds, loading);
#endif
        ObserveDeparture(nowSeconds, loading);
        ObserveCockpit(nowSeconds, loading);
        m_airlock.Observe(m_evidence.Identity().cellFormID,
            !loading && m_settings.mode == BehaviorMode::Automatic && m_settings.departureAnticipation, nowSeconds);
        if (const auto query = m_airlock.Poll(nowSeconds)) QueryAirlock(*query);
        {
            FrameProfiler::Scope scope{ PerfZone::DrainCommands };
            DrainCommands(loading, commandEpoch);
        }
        {
            FrameProfiler::Scope scope{ PerfZone::ProxyMaintenance };
            m_runtime->TickProxyMaintenance(loading);
        }

        const bool automatic = m_settings.mode == BehaviorMode::Automatic;
        if (loading) {
            m_activity.Reset();
            ForgetVanillaDecision();
        } else {
            auto* player = RE::PlayerCharacter::GetSingleton();
            UpdatePlayerActivity(player, nowSeconds);
            if (player && automatic) {
                const auto& location = player->data.location;
                m_motion.Observe(nowSeconds, { location.x, location.y, location.z }, player->parentCell ? player->parentCell->formID : 0);
            }
        }

        auto status = m_protocol->GetStatus();
        std::optional<InterruptReason> blocker;
        {
            FrameProfiler::Scope scope{ PerfZone::AvailabilityCheck };
            blocker = m_runtime->TransitionBlocker(status.sceneHandle ? status.sceneHandle : status.helmetHoldSceneHandle);
        }
        if ((status.active || status.helmetHoldSceneHandle) && blocker) {
            m_protocol->Interrupt(*blocker, false);
            status = m_protocol->GetStatus();
        }
        if (m_protocolDiagnosticsFollowup && blocker != InterruptReason::Menu) {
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
                ObserveVanillaPresentation(status);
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
            m_protocol->Tick(Context{
                .nowSeconds = nowSeconds,
                .environment = m_environmentClass,
                .playerStable = !blocker,
                .inCombat = m_activity.InCombat(),
                .automaticUnsealHeld = m_activity.AutomaticUnsealHeld(nowSeconds),
                .animationAvailable = animationAvailable,
                .loading = loading,
                .deferral = deferral,
                .dialogue = blocker == InterruptReason::Dialogue
            });
        }
#ifdef SUIT_PROTOCOL_TEST_HOOKS
        TickDepartureRaceTest(NowSeconds(), loading);
#endif
        if (const auto fallbacks = m_protocol->GetStatus().automaticFallbacks; fallbacks != m_loggedFallbacks) {
            REX::INFO("[Automatic] used the vanilla instant swap (deferral={}, total={})", EnumName(deferral, kDeferralNames), fallbacks);
            m_loggedFallbacks = fallbacks;
        }
        {
            FrameProfiler::Scope scope{ PerfZone::HairMaintenance };
            m_runtime->TickHairVisibility(loading);
        }

        if (loading) m_companionStagger.Reset();
        else {
            auto* player = RE::PlayerCharacter::GetSingleton();
            m_companionStagger.Observe(nowSeconds, player && player->parentCell ? player->parentCell->formID : 0, m_protocol->GetStatus());
        }
        // Exit Ship can arrive after the frame timestamp but before its command
        // is drained. Companion arrival windows use that event's time, so their
        // first observation must be sampled after the drain as well.
        TickCompanion(NowSeconds(), loading, animationAvailable);
        if (profiler.EndFrame() >= profiler.SpikeThresholdMs()) REX::INFO("[Perf] slow frame: {}", profiler.FormatLastFrame());
        if (std::exchange(m_perfResetPending, false)) {
            profiler.Reset();
            REX::INFO("[Perf] counters reset at frame boundary");
        }
    }

    RuntimeService::FrameSample RuntimeService::SampleFrame()
    {
        FrameProfiler::Scope scope{ PerfZone::EnvironmentProbe };
        FrameSample sample{ .loading = m_runtime->IsLoading() };
        if (sample.loading) return sample;
        m_runtime->RefreshHelmetPresentation();
        sample.identityChanged = m_runtime->ReadEnvironmentIdentity() != m_evidence.Identity();
        if (!sample.identityChanged && m_environmentProbeCountdown > 0) {
            --m_environmentProbeCountdown;
            return sample;
        }
        sample.probe = m_runtime->ProbeEnvironment();
        sample.identityChanged = sample.probe->identity != m_evidence.Identity();
        m_environmentProbeCountdown = sample.probe->vanillaHideValue < 0.5F ? kSealedEnvironmentProbePollFrames : kUnsealedEnvironmentProbePollFrames;
        return sample;
    }

    void RuntimeService::TrackLifecycle(bool loading)
    {
        if (loading || loading != m_wasLoading) m_runtime->InvalidateEquippedHelmet();
        if (loading == m_wasLoading) return;
        m_wasLoading = loading;
        const auto epoch = m_commandEpoch.fetch_add(1, std::memory_order_acq_rel) + 1;
#ifdef SUIT_PROTOCOL_TEST_HOOKS
        m_testDepartureRace = 0;
        m_testFailedScene = 0;
#endif
        REX::INFO("[Command] lifecycle epoch {} on {} loading", epoch, loading ? "entering" : "leaving");
    }

    void RuntimeService::ResetWorld()
    {
        m_companionActorID.store(0, std::memory_order_release);
        if (m_companion) m_companion->DiscardRetiredWorld();
        m_companion.reset();
        m_companionLookupCountdown = 0;
        m_followers.Reset();
#ifdef SUIT_PROTOCOL_TEST_HOOKS
        m_testFollowerUnavailableUntil = 0;
        m_testApproach.reset();
        m_testDepartureRace = 0;
        m_testFailedScene = 0;
#endif
        m_followerActorID.store(0, std::memory_order_release);
        m_companionStagger.Reset();
        m_departure.Reset();
        m_airlock.Reset();
        m_cockpitTransit.Reset();
        m_anticipatingDeparture = false;
        m_lastFollowerTarget = m_suppressedCompanion = 0;
        m_nextCompanionBindAt = 0;
        m_runtime->ResetHelmetSceneAppearance();
        m_runtime->InvalidateEquippedHelmet();
        m_protocol->ResetForLoad();
        m_runtime->ResetHairVisibilityForLoad();
        m_runtime->DestroyProxy();
        ResetEnvironmentEvidence();
        ForgetVanillaDecision();
        m_needsReconcile = true;
    }

    void RuntimeService::DrainCommands(bool loading, std::uint64_t epoch)
    {
        std::vector<CommandEnvelope> commands;
        {
            std::scoped_lock lock{ m_commandLock };
            commands.swap(m_commands);
        }
        const auto actions = std::count_if(commands.begin(), commands.end(), [](const auto& envelope) {
            return !std::holds_alternative<FollowerReport>(envelope.command) &&
                !std::holds_alternative<DepartureReport>(envelope.command) &&
                !std::holds_alternative<AirlockReport>(envelope.command);
        });
        if (actions) REX::INFO("[Command] processing {} queued command(s)", actions);

        for (auto& envelope : commands) {
            // Gameplay commands from an earlier lifecycle epoch, or drained while loading, are dropped.
            const bool current = !loading && envelope.epoch == epoch;
            std::visit([&](auto& value) {
                using T = std::decay_t<decltype(value)>;
                if constexpr (std::is_same_v<T, Request>) {
                    if (current) m_protocol->Submit(value);
                    else REX::INFO("[Command] discarded stale or lifecycle-blocked request");
                } else if constexpr (std::is_same_v<T, InterruptCommand>) {
                    if (current) m_protocol->Interrupt(value.reason, value.forceDesired);
                    else REX::INFO("[Command] discarded stale or lifecycle-blocked interrupt");
                } else if constexpr (std::is_same_v<T, EquipmentCommand>) {
                    if (current) {
                        if (value.actorID == m_suppressedCompanion) m_suppressedCompanion = 0;
                        if (value.actorID == 0x14) HandleEquipmentChange(value);
                        else if (m_companion && m_companion->ActorFormID() == value.actorID) m_companion->EquipmentChanged();
                    }
                } else if constexpr (std::is_same_v<T, CompanionCommand>) {
                    if (current) HandleCompanion(value);
                } else if constexpr (std::is_same_v<T, FollowerReport>) {
#ifdef SUIT_PROTOCOL_TEST_HOOKS
                    if (current && m_testFollowerUnavailableUntil) {
                        if (NowSeconds() < m_testFollowerUnavailableUntil) {
                            value.actorID = 0;
                            value.state = FollowerState::Unavailable;
                        } else {
                            m_testFollowerUnavailableUntil = 0;
                            REX::INFO("[CompanionTest] natural follower reports resumed");
                        }
                    }
#endif
                    if (current && m_followers.Complete(value.token, value.actorID, value.state, NowSeconds())) {
                        m_followerActorID.store(value.actorID, std::memory_order_release);
                    }
                } else if constexpr (std::is_same_v<T, ActivationCommand>) {
                    if (current) HandleActivation(value);
                } else if constexpr (std::is_same_v<T, CockpitExitCommand>) {
                    const auto now = NowSeconds();
                    const auto cell = m_evidence.Identity().cellFormID;
                    const bool accepted = current && m_settings.mode == BehaviorMode::Automatic && m_settings.departureAnticipation &&
                        m_runtime->HasEquippedHelmet() && value.sample.Accept(value.receivedAt, now, cell, m_environmentClass);
                    REX::INFO("[Cockpit] Exit Ship accepted={} current={} delayMs={:.1f} source={:08X} marker={:08X} destination={:08X} environment={} currentCell={:08X}",
                        accepted, current, (now - value.receivedAt) * 1000.0, value.sample.source,
                        value.sample.marker, value.sample.destination, EnumName(value.sample.environment, kEnvironmentNames), cell);
                    if (accepted) {
                        m_protocol->SealForCockpitDeparture();
                        // Recording the cabin is provisional. The companion
                        // requires a fresh matching roster before sealing, so a
                        // query delayed by travel need not lose this event.
#ifdef SUIT_PROTOCOL_TEST_HOOKS
                        REX::INFO("[CompanionTest] cockpit followerState={}", static_cast<int>(m_followers.State(now)));
#endif
                        if (m_settings.companionEnabled && m_companion)
                            m_companion->ArmCockpitArrival(value.sample.source, value.receivedAt);
                        if (cell == value.sample.source) m_cockpitTransit.Begin(cell, now);
                        REX::INFO("[Cockpit] committed instant seal for Exit Ship; visual={}", m_runtime->VisualSealed());
                    }
#ifdef SUIT_PROTOCOL_TEST_HOOKS
                } else if constexpr (std::is_same_v<T, FollowerDelayTestCommand>) {
                    if (current && value.seconds >= 0 && value.seconds <= 20) {
                        m_testFollowerUnavailableUntil = value.seconds ? NowSeconds() + value.seconds : 0;
                        if (value.seconds) m_followers.Reset();
                        REX::INFO("[CompanionTest] follower unavailable for {:.3f}s", value.seconds);
                    }
                } else if constexpr (std::is_same_v<T, CleanupDelayTestCommand>) {
                    if (current && m_companion && value.seconds >= 0 && value.seconds <= 20) {
                        m_companion->TestDelayCleanup(NowSeconds() + value.seconds);
                        REX::INFO("[CompanionTest] cleanup completion delayed for {:.3f}s", value.seconds);
                    }
                } else if constexpr (std::is_same_v<T, DepartureRaceTestCommand>) {
                    if (current && value.action >= 0 && value.action <= 3) {
                        m_testDepartureRace = value.action;
                        m_testFailedScene = 0;
                        m_testDepartureRaceUntil = NowSeconds() + 20.0;
                        m_testDepartureRaceCell = m_evidence.Identity().cellFormID;
                        REX::INFO("[DepartureRaceTest] armed action={} cell={:08X}", value.action, m_testDepartureRaceCell);
                    }
                } else if constexpr (std::is_same_v<T, ApproachTestCommand>) {
                    auto* player = RE::PlayerCharacter::GetSingleton();
                    const auto finite = [](const RE::NiPoint3& p) { return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z); };
                    if (current && !loading && player && player->parentCell && !m_testApproach &&
                        finite(value.start) && finite(value.end) && value.seconds >= 1 && value.seconds <= 10 &&
                        (value.start - player->data.location).Length() <= 2.0F && (value.end - value.start).Length() <= 10.0F) {
                        m_testApproach = ApproachTestPath{ value, player->parentCell->formID, NowSeconds() };
                        REX::INFO("[ApproachTest] start cell={:08X} duration={:.3f}s", player->parentCell->formID, value.seconds);
                    } else REX::WARN("[ApproachTest] rejected invalid, distant, or overlapping path");
                } else if constexpr (std::is_same_v<T, CockpitTestCommand>) {
                    if (current) {
                        const auto destination = m_runtime->ProbeCockpitDestination();
                        REX::INFO("[CockpitTest] marker={:08X} destination={:08X} environment={}", destination.door, destination.cell,
                            EnumName(destination.environment, kEnvironmentNames));
                        CockpitExit::TestAction(value.action);
                    }
#endif
                } else if constexpr (std::is_same_v<T, DepartureReport>) {
                    if (current && value.cell == m_departure.Cell() && value.door == m_departure.Door()) {
#ifdef SUIT_PROTOCOL_TEST_HOOKS
                        const bool race = (m_testDepartureRace == 1 || m_testDepartureRace == 3) &&
                            NowSeconds() < m_testDepartureRaceUntil && value.cell == m_testDepartureRaceCell &&
                            m_departure.Active(NowSeconds());
                        if (race) {
                            const auto action = std::exchange(m_testDepartureRace, 0);
                            // Keep the real refresh token. Inject only the failed
                            // ray result and, for action 1, its activation ordering.
                            if (action == 1) HandleActivation({ value.door });
                            value.accessible = false;
                            REX::INFO("[DepartureRaceTest] denied refresh action={} token={} door={:08X}", action, value.token, value.door);
                        }
#endif
                        const auto destination = value.accessible ? m_runtime->ProbeDepartureDestination(value.door) : StarfieldRuntime::DepartureDestination{};
                        const bool wasActive = m_departure.Active(NowSeconds());
                        const bool firstReport = !m_departure.Reported();
                        if (m_departure.Complete(value.token, value.cell, value.door, destination.cell, destination.environment, NowSeconds()) &&
                            (firstReport || wasActive != m_departure.Active(NowSeconds()))) {
                            REX::INFO("[Departure] door={:08X} source={:08X} destinationDoor={:08X} destination={:08X} environment={}",
                                value.door, value.cell, destination.door, destination.cell, EnumName(destination.environment, kEnvironmentNames));
                        }
#ifdef SUIT_PROTOCOL_TEST_HOOKS
                        if (race) REX::INFO("[DepartureRaceTest] after denied refresh active={} destination={:08X}",
                            m_departure.Active(NowSeconds()), m_departure.Destination());
#endif
                    }
                } else if constexpr (std::is_same_v<T, AirlockReport>) {
                    const auto now = NowSeconds();
                    const bool wasActive = m_airlock.Active(now), hadProgress = m_airlock.Progress();
                    if (current && value.cell == m_evidence.Identity().cellFormID && m_settings.departureAnticipation &&
                        m_settings.mode == BehaviorMode::Automatic &&
                        m_airlock.Complete(value.token, value.cell, value.sample,
                            m_runtime->ProbeAirlockExterior(value.sample.outsideDoor), m_runtime->InSafeAirlockInterior(),
                            m_runtime->CanHideHelmet(), now) &&
                        (!wasActive || wasActive != m_airlock.Active(now) || hadProgress != m_airlock.Progress())) {
                        REX::INFO("[Airlock] active={} progress={} chamber={:08X} outer={:08X} innerState={} outerState={} occupied={} safeInside={}",
                            m_airlock.Active(now), m_airlock.Progress(), value.sample.volume, value.sample.outsideDoor,
                            value.sample.insideState, value.sample.outsideState, value.sample.inChamber, m_runtime->InSafeAirlockInterior());
                    }
                } else if constexpr (std::is_same_v<T, EnvironmentCommand>) {
                    // Explicit reports are stamped with the evidence generation instead.
                    if (loading) {
                        REX::INFO("[Command] discarded explicit environment during loading");
                    } else if (!m_evidence.ApplyExplicitReport(value.environment, value.generation)) {
                        REX::INFO("[Command] discarded stale explicit environment generation {} (current {})", value.generation, m_evidence.Generation());
                    } else {
                        if (value.environment == EnvironmentClass::Unknown) REX::INFO("[Command] explicit environment released to classifier");
                        else REX::INFO("[Command] explicit environment -> {}", EnumName(value.environment, kEnvironmentNames));
                        ReclassifyEnvironment();
                    }
                } else if constexpr (std::is_same_v<T, ApplySettingsCommand>) {
                    const auto modeWas = m_settings.mode;
                    if (value.settings.companionEnabled != m_settings.companionEnabled || value.settings.mode != modeWas) {
                        m_followers.Reset();
                        m_suppressedCompanion = 0;
                    }
                    static_cast<LiveSettings&>(m_settings) = value.settings;
                    m_protocol->SetConfig(value.settings.protocol);
                    m_runtime->ApplySettings(value.settings);
                    if (m_companion) m_companion->ApplySettings(value.settings);
                    if (modeWas != m_settings.mode) {
                        REX::INFO("[Command] mode -> {}", EnumName(m_settings.mode, kModeNames));
                        // Entering Automatic adopts whatever vanilla shows now.
                        ForgetVanillaDecision();
                        m_departure.Reset();
                        m_airlock.Reset();
                        if (m_settings.mode != BehaviorMode::Automatic) m_activity.CancelPostCombatHold();
                    }
                } else if constexpr (std::is_same_v<T, ReconcileCommand>) {
                    if (value.origin != ReconcileOrigin::Load && !current) REX::INFO("[Command] discarded stale or lifecycle-blocked reconciliation");
                    else if (loading) m_needsReconcile = true;
                    else ExecuteReconciliation(value.origin);
                } else {
                    static_assert(std::is_same_v<T, Action>, "unhandled command");
                    const bool diagnostic = value == Action::HelmetDiagnostics || value == Action::ProtocolDiagnostics ||
                        value == Action::PerfDiagnostics || value == Action::CompanionDiagnostics;
                    if (current || diagnostic) Execute(value);
                    else REX::INFO("[Command] discarded stale or lifecycle-blocked action");
                }
            }, envelope.command);
        }
    }

    void RuntimeService::Execute(Action action)
    {
        switch (action) {
        case Action::Toggle: {
            if (!m_runtime->HasEquippedHelmet()) {
                m_runtime->Notify("EQUIP A HELMET FIRST");
                break;
            }
            const auto target = TargetFor(!IsSealed(m_protocol->GetStatus().desired));
            REX::INFO("[Command] ToggleManual -> {}", EnumName(target, kTargetNames));
            m_protocol->Submit(Request{ .target = target, .reason = RequestReason::Manual, .priority = Priority::High, .style = m_settings.manualStyle });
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
        case Action::ProxyStow:
            REX::INFO("[Command] DebugStowProxy");
            m_runtime->SetStowedHelmetVisible(true);
            break;
        case Action::ProxyClear:
            // Really release everything, not the production hide that stashes the clone for reuse.
            REX::INFO("[Command] DebugClearProxies");
            m_runtime->SetStowedHelmetVisible(false);
            m_runtime->DestroyProxy();
            break;
        case Action::HelmetDiagnostics: m_runtime->LogHelmetDiagnostics(); break;
        case Action::ProtocolDiagnostics: LogProtocolDiagnostics(); break;
        case Action::PerfDiagnostics: LogPerfDiagnostics(); break;
        case Action::CompanionDiagnostics:
            REX::INFO("[Follower] state={} actor={:08X} target={:08X} suppressed={:08X}",
                static_cast<int>(m_followers.State(NowSeconds())), m_followers.Actor(NowSeconds()),
                m_followers.Target(NowSeconds()), m_suppressedCompanion);
            if (m_companion) m_companion->Dump();
            else REX::INFO("[Companion] no live session; saved binding {:08X}", PresentationPersistence::Companion());
            break;
        }
    }

    void RuntimeService::BindCompanion(std::uint32_t actorID, bool restoring, bool automatic)
    {
        if (m_companion) {
            if (m_companion->ActorFormID() != actorID) REX::WARN("[Companion] release the current actor before binding another");
            return;
        }
        auto* actor = actorID && actorID != 0x14 ? RE::TESForm::LookupByID<RE::Actor>(actorID) : nullptr;
        auto* npc = actor ? actor->GetNPC() : nullptr;
        auto* race = npc ? npc->GetRace() : nullptr;
        const auto* raceName = race ? race->GetFormEditorID() : nullptr;
        // Follower discovery does not broaden the supported actor/helmet rigs.
        if (!actor || (!restoring && (actor->IsDead() || !raceName || std::string_view{ raceName } != "HumanRace"))) {
            if (!restoring) REX::WARN("[Companion] {:08X} is not an available living human reference", actorID);
            if (automatic && !restoring) m_suppressedCompanion = actorID;
            return;
        }
        if (automatic && !restoring) {
            const auto loaded = actor->loadedData.LockRead();
            if (!*loaded || !(*loaded)->data3D) return; // Retry when the follower arrives.
        }
        auto session = std::make_unique<CompanionSession>(m_settings, m_gameVersionVerified, actor, automatic);
        if (!session->Initialize(restoring)) {
            REX::WARN("[Companion] {:08X} binding rejected; requires loaded 3D, a fitted helmet and a free slot", actorID);
            if (automatic && !restoring) m_suppressedCompanion = actorID;
            return;
        }
        m_companion = std::move(session);
        m_companionActorID.store(actorID, std::memory_order_release);
    }

    void RuntimeService::HandleCompanion(const CompanionCommand& command)
    {
        if (command.action == CompanionAction::Bind) {
            BindCompanion(command.actorID, false);
            return;
        }
        if (!m_companion || m_companion->ActorFormID() != command.actorID) {
            REX::WARN("[Companion] command rejected: actor {:08X} is not the bound session", command.actorID);
            return;
        }
        if (command.action == CompanionAction::Release) {
            m_suppressedCompanion = command.actorID;
            m_companion->RequestRelease(CompanionReleaseReason::Explicit);
        }
        else m_companion->RequestState(command.sealed);
    }

    void RuntimeService::PollFollower(double nowSeconds)
    {
        const auto token = m_followers.Poll(nowSeconds);
        if (!token) return;
        auto* game = RE::GameVM::GetSingleton();
        auto* vm = game ? game->GetVM() : nullptr;
        const bool sent = vm && vm->DispatchStaticCall("SuitProtocolFollowers", "Poll",
            [request = *token](RE::BSScrapArray<RE::BSScript::Variable>& args) {
                args.clear();
                args.resize(1);
                RE::BSScript::PackVariable(args[0], request);
                return true;
            }, RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor>(), 0);
        if (!sent) m_followers.Complete(*token, 0, FollowerState::Unavailable, nowSeconds);
    }

    void RuntimeService::TickCompanion(double nowSeconds, bool loading, bool animationAvailable)
    {
        const bool enabled = m_settings.companionEnabled && m_settings.mode == BehaviorMode::Automatic;
        if (loading) {
            m_followers.Reset();
        } else if (enabled) PollFollower(nowSeconds);
        const bool awaitingRoster = m_followers.AwaitingRoster(nowSeconds, enabled, loading);
        const auto target = enabled && !loading ? m_followers.Target(nowSeconds) : 0;
        if (target != m_lastFollowerTarget && m_followers.State(nowSeconds) != FollowerState::Unavailable) {
            REX::INFO("[Follower] active selection {:08X} -> {:08X}", m_lastFollowerTarget, target);
            m_lastFollowerTarget = target;
            m_suppressedCompanion = 0;
        }
        if (!m_companion && !loading) {
            if (m_companionLookupCountdown) --m_companionLookupCountdown;
            else if (const auto actor = PresentationPersistence::Companion()) {
                m_companionLookupCountdown = 300;
                BindCompanion(actor, true, PresentationPersistence::CompanionAutomatic());
            } else if (target && target != m_suppressedCompanion && nowSeconds >= m_nextCompanionBindAt) {
                m_nextCompanionBindAt = nowSeconds + 1.0;
                BindCompanion(target, false, true);
            }
        }
        if (!m_companion) return;
        // Saved automatic ownership must be restored even when the actor is no
        // longer following. Cleanup finishes before a replacement can enroll.
        if (m_companion->Automatic() && !loading) {
            if (!awaitingRoster && (!enabled || target != m_companion->ActorFormID())) {
                const auto reason = enabled && m_followers.State(nowSeconds) == FollowerState::Unavailable ?
                    CompanionReleaseReason::RosterUnavailable : CompanionReleaseReason::SelectionChanged;
                m_companion->RequestRelease(reason);
            }
        }
        const auto anticipatedCell = m_departure.Active(nowSeconds) ? m_departure.Cell() :
            m_airlock.Active(nowSeconds) && m_airlock.Companion() == m_companion->ActorFormID() ? m_airlock.Cell() : 0;
        m_companion->Tick(nowSeconds, loading || (m_companion->Automatic() && awaitingRoster), animationAvailable, m_companionStagger,
            anticipatedCell, m_followers.StateFor(m_companion->ActorFormID(), nowSeconds));
        if (m_companion->ReleaseComplete()) {
            if (const auto suppressed = m_companion->SuppressedActorAfterRelease())
                m_suppressedCompanion = suppressed;
            m_companionActorID.store(0, std::memory_order_release);
            m_companion.reset();
            m_companionLookupCountdown = 0;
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

    void RuntimeService::HandleActivation(const ActivationCommand& command)
    {
        m_departure.Activate(m_evidence.Identity().cellFormID, command.formID, NowSeconds());
        if (m_settings.mode == BehaviorMode::Automatic && m_settings.departureAnticipation && m_runtime->InSafeAirlockInterior()) {
            auto* reference = RE::TESForm::LookupByID<RE::TESObjectREFR>(command.formID);
            auto* player = RE::PlayerCharacter::GetSingleton();
            const auto base = reference ? reference->GetBaseObject() : nullptr;
            if (base && base->Is(RE::FormType::kDOOR) && player &&
                player->data.location.GetSquaredDistance(reference->data.location) <= 144.0F) {
                if (const auto query = m_airlock.Activate(m_evidence.Identity().cellFormID, command.formID, true, NowSeconds())) QueryAirlock(*query);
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

        m_doorTransit.Begin(cell, NowSeconds());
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
        DepartureSighting nearest{}, current{};
        cell->ForEachReference([&](const RE::NiPointer<RE::TESObjectREFR>& door) {
            const auto base = door->GetBaseObject();
            if (!base || !base->Is(RE::FormType::kDOOR) || door->parentCell != cell || door->IsDeleted() || door->IsDisabled())
                return RE::BSContainer::ForEachResult::kContinue;
            const auto squared = player->data.location.GetSquaredDistance(door->data.location);
            if (!(squared <= kNominationMetres * kNominationMetres)) return RE::BSContainer::ForEachResult::kContinue;
            const auto* extras = door->extraDataList.get();
            if (!extras || !extras->HasType(RE::ExtraDataType::kTeleport)) return RE::BSContainer::ForEachResult::kContinue;
            const auto* lock = extras->GetByType<RE::ExtraLock>();
            if (lock && lock->lock && lock->lock->IsLocked()) return RE::BSContainer::ForEachResult::kContinue;
            const auto offset = door->data.location - player->data.location;
            const DepartureSighting candidate{ door->formID, std::sqrt(squared), { offset.x, offset.y, offset.z } };
            if (!nearest.door || candidate.metres < nearest.metres) nearest = candidate;
            if (candidate.door == m_departure.Door()) current = candidate;
            return RE::BSContainer::ForEachResult::kContinue;
        });
        // Avoid switching back and forth between adjacent doors at equal range.
        return current.door && current.metres <= nearest.metres + 0.5F ? current : nearest;
    }

#ifdef SUIT_PROTOCOL_TEST_HOOKS
    void RuntimeService::TickDepartureRaceTest(double now, bool loading)
    {
        if (!m_testDepartureRace) return;
        if (loading || now >= m_testDepartureRaceUntil || m_testDepartureRaceCell != m_evidence.Identity().cellFormID) {
            REX::INFO("[DepartureRaceTest] expired or left source cell");
            m_testDepartureRace = 0;
            return;
        }
        const auto status = m_protocol->GetStatus();
        if (m_testDepartureRace != 2 || !status.active || status.committed || !status.sceneHandle ||
            status.active->reason != RequestReason::AnticipatedExposure || !m_anticipatingDeparture ||
            m_environmentClass != EnvironmentClass::Breathable || m_runtime->SceneSpeed(status.sceneHandle) < 0.0F) return;
        auto* scenes = OSF::API::RequestSceneAPI();
        if (!scenes) return;
        m_testDepartureRace = 0;
        m_testApproach.reset(); // End the fixture motion so it cannot earn another approach.
        m_departure.Reset();
        UpdateDeparture(now);
        m_testFailedScene = status.sceneHandle;
        REX::INFO("[DepartureRaceTest] withdraw then stop uncommitted scene={} visual={}", status.sceneHandle, m_runtime->VisualSealed());
        // Cancel externally: our normal StopTransition deliberately retires
        // ownership because its caller already settled the protocol itself.
        REX::INFO("[DepartureRaceTest] external stop accepted={}", scenes->StopScene(status.sceneHandle));
    }

    void RuntimeService::TickApproachTest(double now, bool loading)
    {
        if (!m_testApproach) return;
        auto* player = RE::PlayerCharacter::GetSingleton();
        const auto& test = *m_testApproach;
        const auto elapsed = now - test.startAt;
        bool has3D = false;
        if (player) {
            const auto loaded = player->loadedData.LockRead();
            has3D = *loaded && (*loaded)->data3D;
        }
        // This controls only a short trajectory in an already positioned private
        // fixture. Loading, another cell or a stalled clock cancels it outright.
        if (loading || !player || !has3D || !player->parentCell ||
            player->parentCell->formID != test.cell || elapsed < 0 || elapsed > test.path.seconds + 0.5) {
            REX::WARN("[ApproachTest] cancelled by world or timing boundary");
            m_testApproach.reset();
            return;
        }
        const float fraction = std::min(1.0F, static_cast<float>(elapsed / test.path.seconds));
        player->SetPosition(test.path.start + (test.path.end - test.path.start) * fraction, true);
        if (fraction >= 1.0F) {
            REX::INFO("[ApproachTest] done cell={:08X} xyz={:.4f},{:.4f},{:.4f}", test.cell,
                player->data.location.x, player->data.location.y, player->data.location.z);
            m_testApproach.reset();
        }
    }
#endif

    void RuntimeService::ObserveDeparture(double nowSeconds, bool loading)
    {
        if (loading || m_settings.mode != BehaviorMode::Automatic || !m_settings.departureAnticipation ||
            !m_runtime->CanHideHelmet()) {
            m_departure.Reset();
            m_nextDepartureScanAt = 0.0;
            return;
        }
        const auto sourceCell = m_evidence.Identity().cellFormID;
        if (nowSeconds >= m_nextDepartureScanAt || sourceCell != m_departure.Cell()) {
            m_nextDepartureScanAt = nowSeconds + 0.2;
            const auto sighting = DepartureTarget();
            m_departure.Observe(sourceCell, sighting.door, sighting.toDoor, nowSeconds);
        }
        const auto token = m_departure.Poll(nowSeconds);
        if (!token) return;
        auto* game = RE::GameVM::GetSingleton();
        auto* vm = game ? game->GetVM() : nullptr;
        const auto cell = m_departure.Cell(), door = m_departure.Door();
        const bool sent = vm && vm->DispatchStaticCall("SuitProtocolDeparture", "Poll",
            [request = *token, cell, door](RE::BSScrapArray<RE::BSScript::Variable>& args) {
                args.clear();
                args.resize(3);
                RE::BSScript::PackVariable(args[0], request);
                RE::BSScript::PackVariable(args[1], cell);
                RE::BSScript::PackVariable(args[2], door);
                return true;
            }, RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor>(), 0);
        if (!sent) m_departure.Complete(*token, cell, door, 0, EnvironmentClass::Unknown, nowSeconds);
    }

    void RuntimeService::QueryAirlock(const AirlockCycle::Query& query)
    {
        if (query.activation) REX::INFO("[Airlock] checking activation {:08X} in cell {:08X}", query.activation, query.cell);
        auto* game = RE::GameVM::GetSingleton();
        auto* vm = game ? game->GetVM() : nullptr;
        const auto companion = m_companion ? m_companion->ActorFormID() : 0;
        const bool sent = vm && vm->DispatchStaticCall("SuitProtocolAirlock", "Poll",
            [query, companion](RE::BSScrapArray<RE::BSScript::Variable>& args) {
                args.clear();
                args.resize(5);
                RE::BSScript::PackVariable(args[0], query.token);
                RE::BSScript::PackVariable(args[1], query.cell);
                RE::BSScript::PackVariable(args[2], query.activation);
                RE::BSScript::PackVariable(args[3], query.volume);
                RE::BSScript::PackVariable(args[4], companion);
                return true;
            }, RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor>(), 0);
        if (!sent) m_airlock.Complete(query.token, query.cell, {}, EnvironmentClass::Unknown, false, false, NowSeconds());
    }

    void RuntimeService::ObserveCockpit(double nowSeconds, bool loading)
    {
        const bool enabled = !loading && m_settings.mode == BehaviorMode::Automatic && m_settings.departureAnticipation;
        const auto clearSample = [this]() {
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
        if (!seated || !ui || !ui->IsMenuOpen("TakeoffMenu")) {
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
        const bool active = m_settings.mode == BehaviorMode::Automatic && m_settings.departureAnticipation &&
            (m_departure.Active(nowSeconds) || m_airlock.Active(nowSeconds) ||
                m_cockpitTransit.Waiting(m_evidence.Identity().cellFormID, nowSeconds));
        if (active == m_anticipatingDeparture) return;
        m_anticipatingDeparture = active;
        if (active) m_protocol->Submit({ .target = TargetState::Sealed, .reason = RequestReason::AnticipatedExposure,
            .priority = Priority::MediumHigh, .style = m_settings.automaticStyle });
        // Releasing anticipation changes our overlay, never vanilla's own
        // intent. Forgetting it here fabricated a Decision edge, which wiped a
        // deliberate player choice and defeated the Reasserted suppression.
        else m_protocol->CancelAnticipatedExposure();
        REX::INFO("[Departure] player anticipation {}", active ? "started" : "released");
    }

    void RuntimeService::UpdatePlayerActivity(RE::PlayerCharacter* player, double nowSeconds)
    {
        switch (m_activity.Update(player != nullptr, player && player->combatController)) {
        case PlayerActivityTracker::CombatEdge::Entered:
            // Combat is a deferral, never a reason to seal: vanilla decides.
            if (m_settings.mode == BehaviorMode::Automatic) m_activity.ArmPostCombatHold();
            break;
        case PlayerActivityTracker::CombatEdge::Exited: {
            const double holdSeconds = std::max(0.0, static_cast<double>(m_settings.combatUnsealHoldSeconds));
            if (m_activity.StartPostCombatHold(nowSeconds, holdSeconds)) REX::INFO("[Automatic] combat ended; automatic motion waits {:.2f}s", holdSeconds);
            break;
        }
        case PlayerActivityTracker::CombatEdge::None: break;
        }
    }

    // Automatic mode's trigger: vanilla's preference plus environment rules, performed as
    // motion. Also supplies the weakest breathable evidence.
    void RuntimeService::ObserveVanillaPresentation(const Status& status)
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

        const auto edge = m_vanilla.Observe(*m_protocol, *m_runtime, m_settings.automaticStyle, observed);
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
        if (blocker) return DeferralFromInterrupt(*blocker);
        if (m_activity.AutomaticUnsealHeld(nowSeconds)) return DeferralReason::Combat;
        if (const auto motion = m_motion.Deferral(nowSeconds); motion != DeferralReason::None) return motion;
        return m_runtime->ReadBodyDeferral();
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

        // Manual mode keeps the instant safety seal. Automatic mirrors the
        // vanilla rule as an ordinary automatic request instead, so the equip
        // still plays on the exposed side, defers, or falls back to the
        // instant swap. It backstops a vanilla show that the committed
        // write-back masked, and merges with the observed decision.
        const bool automatic = m_settings.mode == BehaviorMode::Automatic;
        m_protocol->Submit(Request{
            .target = TargetState::Sealed,
            .reason = RequestReason::UnsafeEnvironment,
            .priority = automatic ? Priority::High : Priority::Critical,
            .style = automatic ? m_settings.automaticStyle : AnimationStyle::Full
        });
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
        m_environmentProbeCountdown = 0;
        ApplyEnvironmentClassification({});
    }

    void RuntimeService::OnSceneEvent(const OSF::API::OSFSceneEvent* event, void* context)
    {
        if (!event || event->size < sizeof(OSF::API::OSFSceneEvent) || !context) return;
        auto& self = *static_cast<RuntimeService*>(context);
        try {
            std::scoped_lock lock{ self.m_protocolLock };
            if (self.m_worldResetPending.load(std::memory_order_acquire) || EngineMutationBlocked()) return;
            if (self.m_protocol && !self.m_needsReconcile && self.m_runtime->AcceptsSceneEvent(*event)) {
                self.m_runtime->OnHelmetSceneEvent(*event);
                if (event->eventType == OSF::API::SceneEventType::kCue) self.m_protocol->OnCue(event->sceneHandle, event->cue ? event->cue : "");
                else if (event->eventType == OSF::API::SceneEventType::kSceneEnd) {
                    bool succeeded = event->result == 0;
#ifdef SUIT_PROTOCOL_TEST_HOOKS
                    if (event->sceneHandle == self.m_testFailedScene) {
                        self.m_testFailedScene = 0;
                        // OSF treats explicit cancellation as a successful end.
                        // Keep its real callback/ownership, inject only failure.
                        succeeded = false;
                        REX::INFO("[DepartureRaceTest] real scene end handle={} providerResult={} injectedFailure=true", event->sceneHandle, event->result);
                    }
#endif
                    self.m_protocol->OnSceneEnd(event->sceneHandle, succeeded);
                }
            }
            if (self.m_companion) self.m_companion->OnSceneEvent(*event);
        } catch (...) {
            REX::ERROR("[Runtime] helmet scene callback failed");
        }
    }

    void RuntimeService::LogProtocolDiagnostics()
    {
        const auto status = m_protocol->GetStatus();
        const auto blocker = m_runtime->TransitionBlocker(status.sceneHandle ? status.sceneHandle : status.helmetHoldSceneHandle);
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
            REX::INFO("[ProtocolDump] {} target={} reason={} priority={} style={}", label, EnumName((*request)->target, kTargetNames),
                EnumName((*request)->reason, kRequestReasonNames), static_cast<unsigned>((*request)->priority), EnumName((*request)->style, kStyleNames));
        }
        if (status.active) REX::INFO("[ProtocolDump] active handle={} committed={}", status.sceneHandle, status.committed);

        const auto intent = m_vanilla.Intent();
        const auto sighting = DepartureTarget();
        REX::INFO("[AirlockDump] chamber={:08X} outer={:08X} cell={:08X} active={} progress={} companion={:08X} safeInside={}",
            m_airlock.Volume(), m_airlock.OutsideDoor(), m_airlock.Cell(), m_airlock.Active(NowSeconds()), m_airlock.Progress(),
            m_airlock.Companion(), m_runtime->InSafeAirlockInterior());
        REX::INFO("[DepartureDump] nearby={:08X} range={:.2f}m door={:08X} source={:08X} destination={:08X} armed={} active={} enabled={}",
            sighting.door, sighting.metres, m_departure.Door(),
            m_departure.Cell(), m_departure.Destination(), m_departure.Armed(), m_departure.Active(NowSeconds()),
            m_settings.departureAnticipation);
        REX::INFO("[ProtocolDump] availability={} blocker={} loading={} animation={} rejectUnsafeUnseal={} safeDwell={:.2f}s cooldown={:.2f}s "
            "combat={} combatHoldUntil={:.3f} adoptionCheck={}", blocker ? "BLOCKED" : "AVAILABLE",
            blocker ? EnumName(*blocker, kInterruptReasonNames) : "NONE", m_runtime->IsLoading(), m_runtime->AnimationAvailable(),
            m_settings.protocol.rejectUnsafeUnseal, m_settings.protocol.safeDwellSeconds, m_settings.protocol.transitionCooldownSeconds,
            m_activity.InCombat(), m_activity.HoldUntil(), m_confirmEnvironmentFromAdoption);
        REX::INFO("[ProtocolDump] automatic vanillaIntent={} deferral={} timeout={:.2f}s fallbacks={} fitted={} speed={:.2f}m/s vertical={:.2f}m/s",
            intent ? EnumName(*intent, kTargetNames) : "UNKNOWN", EnumName(ReadAutomaticDeferral(blocker, NowSeconds()), kDeferralNames),
            m_settings.protocol.deferralTimeoutSeconds, status.automaticFallbacks, m_runtime->EquippedHelmetFitted(), m_motion.HorizontalSpeed(),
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
        if (!m_initFailed) m_commands.push_back({ CockpitExitCommand{ m_cockpitSample, NowSeconds() }, m_cockpitSampleEpoch });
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
        if (actorID && (actorID == 0x14 || actorID == m_companionActorID.load(std::memory_order_acquire) ||
            actorID == m_followerActorID.load(std::memory_order_acquire))) {
            Enqueue(EquipmentCommand{ actorID, event.baseObject, event.equipped });
        }
        return RE::BSEventNotifyControl::kContinue;
    }

    RE::BSEventNotifyControl RuntimeService::ProcessEvent(const RE::TESActorActivatedRefEvent& event, RE::BSTEventSource<RE::TESActorActivatedRefEvent>*)
    {
        // Resolve the door and inspect its extras only on the frame drain.
        if (event.actor.get() == RE::PlayerCharacter::GetSingleton() && event.target) Enqueue(ActivationCommand{ event.target->GetFormID() });
        return RE::BSEventNotifyControl::kContinue;
    }
}
