#include "RuntimeService.h"
#include "Core/DiagnosticNames.h"
#include "Integration/ActorFrame.h"
#include "Integration/AirlockAccess.h"
#include "Integration/ApparelVisibilityHook.h"
#include "Integration/HelmetAcoustics.h"
#include "Integration/HelmetGripRuntime.h"
#include "Integration/HelmetVisorHUD.h"
#include "Integration/OSFEngineAPI.h"
#include "Integration/PapyrusDispatch.h"
#include "Integration/PoseTelemetry.h"
#include "Integration/PresentationPersistence.h"
#include "Integration/ReferenceState.h"
#include "Profiling/Profile.h"
#include "Profiling/ProfilerHost.h"
#include "Util/Clock.h"
#include "Util/FrameProfiler.h"

#include <algorithm>
#include <chrono>
#include <ranges>

namespace SuitProtocol
{
    namespace
    {
        bool HasPlayerWorld()
        {
            if (EngineMutationBlocked()) return false;
            static const RE::BSFixedString mainMenu{ "MainMenu" };
            auto* ui = RE::UI::GetSingleton();
            if (!ui || ui->IsMenuOpen(mainMenu)) return false;
            auto* player = RE::PlayerCharacter::GetSingleton();
            return player && player->parentCell && player->parentCell->IsAttached();
        }

        bool IsPlayerTelemetryMotionActive(const Status& status, const StarfieldRuntime& runtime) noexcept
        {
            return status.phase != Phase::Reconciling && (
                status.active.has_value() ||
                status.pending.has_value() ||
                status.redirecting ||
                (status.helmetHoldSceneHandle != 0 && (!status.holdingHelmet || status.helmetHoldReleasing)) ||
                runtime.HasActiveTelemetryMotion());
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
                    } catch (const std::exception& e) {
                        REX::ERROR("[Runtime] helmet frame processing failed: {}", e.what());
                    } catch (...) {
                        REX::ERROR("[Runtime] helmet frame processing failed");
                    }
                    self.m_pending.store(false, std::memory_order_release);
                }, this);
                if (!posted) m_pending.store(false, std::memory_order_release);
            }

            void Destroy() override {}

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
        static auto* service = new RuntimeService;
        return *service;
    }

    bool RuntimeService::Initialize()
    {
        if (m_tickInstalled) return true;
        const auto fail = [this](const char* message) {
            REX::ERROR("[Runtime] {}", message);
            std::scoped_lock lock{ m_commandLock };
            m_initFailed = true;
            m_commands.clear();
            m_hasCommands.store(false, std::memory_order_release);
            return false;
        };
        const auto* tasks = SFSE::GetTaskInterface();
        const auto* engine = OSF::API::RequestEngineAPI();
        if (!tasks || tasks->Version() < SFSE::TaskInterface::kVersion || !engine) {
            return fail("SFSE tasks and OSF Animation Engine Services API are required");
        }
        if (!PresentationPersistence::Register()) {
            REX::WARN("[Runtime] OSF per-save persistence unavailable; manual helmet position and legacy AV migration disabled");
        }
        m_engineEventToken = engine->Subscribe([](OSF::API::EngineEvent event, void* context) {
            if (event != OSF::API::EngineEvent::WorldReset) return;
            SP_PROFILE_SCOPE("Event.WorldReset");
            SP_PROFILE_HOST_WORLD_RESET("engine-world-reset");
            ApparelVisibilityHook::ClearAllOverrides();
            auto& self = *static_cast<RuntimeService*>(context);
            self.m_followerWatchToken.store(0, std::memory_order_release);
            self.m_commandEpoch.fetch_add(1, std::memory_order_acq_rel);
            self.m_worldResetPending.store(true, std::memory_order_release);
            self.PublishFavoriteHelmetState(false);
            self.ResetPendingFavoriteEquip();
            self.SuspendWorldCommands();
            // Drop companion NiPointer<RE::Actor> refs synchronously before world teardown so
            // old-universe actors destruct cleanly during Main::ResetWorld (Unity/NG+, New Game).
            // During an unconditional engine reset/quit (Main+0x2E / +0x28), discard all refs
            // now; for SaveLoadEvent loads that may be refused (e.g. F9 with no quicksave),
            // retain only our cloned companion visuals so Tick can detach them if the old
            // skeleton stays live.
            std::scoped_lock lock{ self.m_protocolLock };
            // Also clear the outgoing choice when the optional persistence client is unavailable.
            PresentationPersistence::SetManualHelmet(ManualHelmet::Unset);
            if (self.m_initialized) {
                self.ReleaseRetiredWorldRefsLocked(EngineMutationBlocked());
            }
        }, this);
        if (!m_engineEventToken) return fail("Animation world-reset subscription failed");
        static FrameTickTask frameTickTask{ engine };
        tasks->AddPermanentTask(&frameTickTask);
        m_tickInstalled = true;
        REX::DEBUG("[Runtime] helmet processing scheduled through OSF Animation's frame service");
        return true;
    }

    bool RuntimeService::InitializeOnFrame()
    {
        std::scoped_lock lock{ m_protocolLock };
        // The first reconciliation can touch saved presentation immediately.
        // Use the Settings snapshot received during startup for that first frame.
        {
            std::scoped_lock commands{ m_commandLock };
            std::erase_if(m_commands, [this](const CommandEnvelope& envelope) {
                const auto* apply = std::get_if<ApplySettingsCommand>(&envelope.command);
                if (apply) m_settings = apply->settings;
                return apply != nullptr;
            });
            m_hasCommands.store(!m_commands.empty(), std::memory_order_release);
        }
        m_runtime = std::make_unique<StarfieldRuntime>(m_settings, m_variation);
        if (!m_runtime->Initialize()) return false;
        m_protocol = std::make_unique<Protocol>(*m_runtime);

        if (auto* source = RE::TESActorActivatedRefEvent::GetEventSource())
            source->RegisterSink(static_cast<RE::BSTEventSink<RE::TESActorActivatedRefEvent>*>(this));
        if (auto* source = RE::TESLoadGameEvent::GetEventSource())
            source->RegisterSink(static_cast<RE::BSTEventSink<RE::TESLoadGameEvent>*>(this));
        if (auto* source = RE::TESEquipEvent::GetEventSource())
            source->RegisterSink(static_cast<RE::BSTEventSink<RE::TESEquipEvent>*>(this));
        InstallMenuStateSink();

        m_initialized = true;
        REX::INFO("[Runtime] Suit Protocol initialized in {} mode", EnumName(m_settings.mode, kModeNames));
        return true;
    }

    bool RuntimeService::Enqueue(Command command)
    {
        SP_PROFILE_LOCK(std::scoped_lock<std::mutex>, lock, "Lock.CommandQueue", m_commandLock);
        if (m_initFailed || (!m_worldCommandsOpen && !CanWaitForWorld(command))) return false;
        m_commands.push_back({ std::move(command), m_commandEpoch.load(std::memory_order_acquire) });
        m_hasCommands.store(true, std::memory_order_release);
        return true;
    }

    void RuntimeService::QueueApplySettings(LiveSettings settings)
    {
        std::scoped_lock lock{ m_commandLock };
        if (m_initFailed) return;
        const auto epoch = m_commandEpoch.load(std::memory_order_acquire);
        if (!m_commands.empty()) {
            // A queued toggle or request must see the settings at its position
            // in the queue, even when another settings event follows it.
            auto& envelope = m_commands.back();
            if (auto* existing = std::get_if<ApplySettingsCommand>(&envelope.command)) {
                existing->settings = std::move(settings);
                envelope.epoch = epoch;
                m_hasCommands.store(true, std::memory_order_release);
                return;
            }
        }
        m_commands.push_back({ ApplySettingsCommand{ std::move(settings) }, epoch });
        m_hasCommands.store(true, std::memory_order_release);
    }

    void RuntimeService::QueueCompanion(CompanionAction action, std::uint32_t actor, bool sealed)
    {
        Enqueue(CompanionCommand{ action, actor, sealed });
    }

    bool RuntimeService::QueueFavoriteToggle(std::uint32_t formID)
    {
        ResetPendingFavoriteEquip();
        return Enqueue(FavoriteToggleCommand{ formID });
    }

    std::uint64_t RuntimeService::BeginFavoriteEquip(std::uint32_t formID)
    {
        if (!formID || !m_worldOpen.load(std::memory_order_acquire)) return 0;
        std::scoped_lock lock{ m_favoriteEquipLock };
        return m_pendingFavoriteEquip.Arm(formID, Util::NowSeconds());
    }

    void RuntimeService::CancelFavoriteEquip(std::uint64_t token)
    {
        if (!token) return;
        std::scoped_lock lock{ m_favoriteEquipLock };
        m_pendingFavoriteEquip.Cancel(token);
    }

    bool RuntimeService::HasPendingFavoriteEquip(std::uint32_t formID, double nowSeconds)
    {
        if (!formID) return false;
        std::scoped_lock lock{ m_favoriteEquipLock };
        return m_pendingFavoriteEquip.Matches(formID, nowSeconds);
    }

    bool RuntimeService::ConsumeFavoriteEquip(std::uint32_t formID, double nowSeconds)
    {
        if (!formID) return false;
        std::scoped_lock lock{ m_favoriteEquipLock };
        return m_pendingFavoriteEquip.Consume(formID, nowSeconds);
    }

    void RuntimeService::ResetPendingFavoriteEquip()
    {
        std::scoped_lock lock{ m_favoriteEquipLock };
        m_pendingFavoriteEquip.Reset();
    }

    void RuntimeService::PublishFavoriteHelmetState(bool ready) noexcept
    {
        FavoriteHelmetSnapshot snapshot{};
        if (ready && m_runtime) {
            snapshot.ready = true;
            snapshot.equippedHelmet = m_runtime->EquippedHelmetForm();
            snapshot.excluded = m_runtime->HelmetPresentationExcluded();
        }
        m_favoriteHelmetState.store(PackFavoriteHelmetSnapshot(snapshot), std::memory_order_release);
    }

    void RuntimeService::Tick()
    {
        SP_PROFILE_HOST_POLL();
        if (!HasPlayerWorld()) {
            if (Telemetry::PoseTelemetry::Get().IsRecording()) {
                Telemetry::PoseTelemetry::Get().StopAndFlush("world-closed");
            }
            // Drop retired-world actors, scene-graph refs, and fade handles as
            // soon as WorldReset arrives (including while at the main menu),
            // instead of keeping them alive across teardown until the next world.
            if (m_initialized && !EngineMutationBlocked() && m_worldResetPending.exchange(false, std::memory_order_acq_rel)) {
                SP_PROFILE_SCOPE("Tick.WorldReset");
                SP_PROFILE_LOCK(std::scoped_lock<std::recursive_mutex>, lock, "Lock.Protocol", m_protocolLock);
                ResetWorld(true);
            }
            PublishFavoriteHelmetState(false);
            ResetPendingFavoriteEquip();
            SuspendWorldCommands();
            m_protocolDiagnosticsFollowup = false;
            m_wasLoading = true;
            return;
        }
        if (!m_initialized) {
            if (m_initFailed) return;
            SP_PROFILE_SCOPE("Boot.InitializeRuntime");
            FrameProfiler::Scope initTime{ PerfZone::InitializeRuntime };
            if (!InitializeOnFrame()) {
                std::scoped_lock lock{ m_commandLock };
                m_initFailed = true;
                m_commands.clear();
                m_hasCommands.store(false, std::memory_order_release);
                REX::ERROR("[Runtime] Suit Protocol could not start; helmets keep the vanilla presentation");
                return;
            }
        }

        {
        SP_PROFILE_SCOPE("Tick.Total");
        auto& profiler = FrameProfiler::Get();
        const double nowSeconds = Util::NowSeconds();
        profiler.BeginFrameAt(nowSeconds * 1000.0);
        const bool animationReady = m_runtime->AnimationAvailable();
        if (animationReady && !m_sceneEventToken) {
            m_sceneEventToken = m_runtime->RegisterSceneEventCallback(&OnSceneEvent, this, 0,
                OSF::API::SceneEventType::kCue | OSF::API::SceneEventType::kSceneEnd | OSF::API::SceneEventType::kNodeTransition);
            if (m_sceneEventToken) REX::DEBUG("[Runtime] registered synchronous OSF native scene events (token {:#018x})", m_sceneEventToken);
        }
        const bool animationAvailable = animationReady && m_sceneEventToken;
        const auto ui = SP_PROFILE_CALL("Tick.FrameUI", SampleFrameUI());
        const bool loading = ui.loading || !m_runtime->GetActor();

        SP_PROFILE_LOCK(std::scoped_lock<std::recursive_mutex>, lock, "Lock.Protocol", m_protocolLock);
        TrackLifecycle(loading);
        const auto commandEpoch = m_commandEpoch.load(std::memory_order_acquire);
        if (m_worldResetPending.exchange(false, std::memory_order_acq_rel)) {
            SP_PROFILE_SCOPE("Tick.WorldReset");
            ResetWorld();
        }

        // Blocking menus still interrupt scenes, but their paused time cannot advance a door.
        const double pausedSeconds = m_doorPause.Update(nowSeconds, !loading && ui.simulationPaused);
        if (!loading && pausedSeconds > 0.0) {
            m_loadDoor.ShiftClock(pausedSeconds);
            m_airlock.ShiftClock(pausedSeconds);
            m_weaponHolster.ShiftClock(pausedSeconds);
        }
        const bool pauseSkipped = !loading && !m_needsReconcile && ui.pauseFrozen;
        if (pauseSkipped) {
            // Non-blocking pausing menus and Photo Mode freeze gameplay simulation.
            // Drain queued commands, freeze any active player/companion scenes, and
            // skip per-frame environment, policy, and companion polling until resume.
            bool drainedCommands = false;
            {
                SP_PROFILE_SCOPE("Tick.DrainCommands");
                FrameProfiler::Scope scope{ PerfZone::DrainCommands };
                drainedCommands = DrainCommands(ui, false, animationAvailable, commandEpoch, nowSeconds);
            }
            auto status = m_protocol->GetStatus();
            if (status.active || status.pending || status.helmetHoldSceneHandle ||
                status.photoModeHeld || status.dialogueHeld) {
                ActorFrame frame{ *m_runtime, *m_protocol, m_activity, nowSeconds, ui, false, animationAvailable };
                std::optional<InterruptReason> blocker;
                {
                    SP_PROFILE_SCOPE("Tick.Availability");
                    FrameProfiler::Scope scope{ PerfZone::AvailabilityCheck };
                    blocker = frame.CheckAvailability(status, false);
                }
                {
                    SP_PROFILE_SCOPE("Tick.Protocol");
                    FrameProfiler::Scope scope{ PerfZone::ProtocolTick };
                    frame.TickProtocol(blocker);
                }
                status = m_protocol->GetStatus();
            }
            if (ui.photoMode) {
                FrameProfiler::Scope scope{ PerfZone::ProxyMaintenance };
                SP_PROFILE_CALL("Tick.ProxyMaintenance", m_runtime->TickProxyMaintenance(false));
            }
            if (ui.photoMode && !status.photoModeHeld) {
                FrameProfiler::Scope scope{ PerfZone::HairMaintenance };
                SP_PROFILE_CALL("Tick.HairVisibility", m_runtime->TickHairVisibility(false));
            }
            if (!m_companions.empty()) {
                SP_PROFILE_SCOPE("Tick.CompanionTick");
                FrameProfiler::Scope scope{ PerfZone::CompanionTick };
                SP_PROFILE_GAUGE("Companion.ActiveCount", static_cast<std::int64_t>(m_companions.size()));
                for (auto& [id, session] : m_companions) {
                    session->TickPaused(nowSeconds, ui, animationAvailable);
                }
            }
            if (drainedCommands) {
                PublishHelmetStates(status);
            }
            if constexpr (Build::kDevTelemetry) {
                SP_PROFILE_SCOPE("Tick.DevTelemetry");
                Telemetry::PoseTelemetry::Get().UpdateAutoCapture(false, true, nowSeconds);
            }
        } else {
            bool areaChanged = false;
            if (loading) {
                m_frameManualCommand.reset();
                PublishFavoriteHelmetState(false);
                ResetPendingFavoriteEquip();
                m_place.MarkFaded();
                m_airlock.Reset();
                m_loadDoor.Reset();
                m_weaponHolster.Reset();
                m_companionStagger.Reset();
            } else {
                SP_PROFILE_SCOPE("Tick.Environment");
                FrameProfiler::Scope environmentTime{ PerfZone::Environment };
                if (Grip::HasPendingRuntimeFit()) {
                    SP_PROFILE_CALL("Tick.CollectFit", Grip::CollectRuntimeFit());
                }
                const auto step = SP_PROFILE_CALL("Tick.PlaceObserve",
                    m_place.Observe(m_runtime->ReadPlace(&m_place.Current()), ui.fading, m_needsReconcile));
                areaChanged = step.areaChanged;

                const auto protocolStatus = m_protocol->GetStatus();
                const bool forceConditions = m_needsReconcile || areaChanged || step.cellChanged ||
                    HelmetPolicyCadence::NeedsFreshPolicy(protocolStatus);
                SP_PROFILE_CALL("Tick.HelmetPresentation",
                    m_runtime->RefreshHelmetPresentation(nowSeconds, forceConditions, &protocolStatus));
                if (m_needsReconcile) {
                    ExecuteReconciliation(ReconcileOrigin::Load);
                } else {
                    m_place.Commit(step.place);
                    // Vanilla starts or stops drawing the suit on a settlement
                    // boundary or a suit change, with no helmet equipment event.
                    if (const bool excluded = m_runtime->HelmetPresentationExcluded(); excluded != m_excluded) {
                        REX::INFO("[Runtime] helmet presentation {}; reconciling", excluded ? "yields to vanilla" : "resumes");
                        m_runtime->DestroyProxy();
                        ExecuteReconciliation(ReconcileOrigin::Forced);
                        m_nextCompanionBindAt = 0.0;
                    }
                }
                if (areaChanged || step.cellChanged) m_nextCompanionBindAt = 0.0;
                if (!ui.simulationPaused) {
                    m_airlock.Observe(m_place.Current().cell, m_settings.mode == BehaviorMode::Automatic, nowSeconds);
                    if (m_airlock.PollDue(nowSeconds)) PollAirlock(nowSeconds);
                    PollLoadDoor(step.place.valid ? m_place.Current().cell : 0U, ui.fading, nowSeconds);
                }
                if (m_runtime->HasPresentationSample()) {
                    SP_PROFILE_CALL("Tick.ExposureAudio",
                        m_runtime->ObserveExposure(nowSeconds, m_runtime->AtmosphereSafe(),
                            m_airlock.Active(nowSeconds) || m_loadDoor.Active(nowSeconds)));
                }
            }

            {
                SP_PROFILE_SCOPE("Tick.DrainCommands");
                FrameProfiler::Scope scope{ PerfZone::DrainCommands };
                (void)DrainCommands(ui, loading, animationAvailable, commandEpoch, nowSeconds);
            }

            const bool automatic = m_settings.mode == BehaviorMode::Automatic;
            ActorFrame frame{ *m_runtime, *m_protocol, m_activity, nowSeconds, ui, loading, animationAvailable };
            {
                FrameProfiler::Scope scope{ PerfZone::ProxyMaintenance };
                SP_PROFILE_CALL("Tick.ProxyMaintenance", m_runtime->TickProxyMaintenance(loading));
            }
            if (SP_PROFILE_CALL("Tick.ActivityObserve", frame.ObserveActivity(automatic))) {
                REX::DEBUG("[Automatic] combat ended; automatic removal waits {:.2f}s", kPostCombatCalmSeconds);
            }

            const bool loadDoorSealing = !loading && m_loadDoor.Active(nowSeconds);
            auto status = m_protocol->GetStatus();
            std::optional<InterruptReason> blocker;
            bool blockerSampled = false;
            const auto ensureBlocker = [&](bool recordZone = true) -> std::optional<InterruptReason> {
                if (!blockerSampled) {
                    SP_PROFILE_SCOPE("Tick.Availability");
                    if (recordZone) {
                        FrameProfiler::Scope scope{ PerfZone::AvailabilityCheck };
                        blocker = frame.CheckAvailability(status, loadDoorSealing);
                    } else {
                        blocker = frame.CheckAvailability(status, loadDoorSealing);
                    }
                    blockerSampled = true;
                }
                return blocker;
            };
            {
                FrameProfiler::Scope scope{ PerfZone::AvailabilityCheck };
                if (loading || status.active || status.pending || status.helmetHoldSceneHandle ||
                    status.photoModeHeld || status.dialogueHeld || m_weaponHolster.Active() ||
                    m_protocolDiagnosticsFollowup) {
                    (void)ensureBlocker(false);
                }
            }
            const bool canPerspectiveHandoff = status.active && !status.redirecting &&
                (!status.committed || (!IsSealed(status.active->target) &&
                                       status.carrier == HelmetCarrier::Hand &&
                                       !status.holdingHelmet));
            if (!loading && !ui.fading && !blocker && canPerspectiveHandoff &&
                m_runtime->CanSwitchToFirstPerson(status.sceneHandle) &&
                SP_PROFILE_CALL("Tick.PerspectiveHandoff", m_protocol->TrySwitchPerspective(true))) {
                status = m_protocol->GetStatus();
            }
            if (m_protocolDiagnosticsFollowup && !loading && blocker != InterruptReason::Menu) {
                m_protocolDiagnosticsFollowup = false;
                REX::INFO("[ProtocolDump] follow-up after diagnostic menu closed");
                LogProtocolDiagnostics();
            }

            if (!loading && m_weaponHolster.Active()) {
                const auto weaponState = m_runtime->WeaponState();
                const auto holsterAction = m_weaponHolster.UpdateBeforeProtocol({
                    .now = nowSeconds,
                    .weapon = weaponState,
                    .aiming = m_runtime->IsAiming(),
                    .blocker = ensureBlocker(false),
                    .pauseFrozen = ui.pauseFrozen,
                    .helmetExcluded = m_runtime->HelmetPresentationExcluded(),
                    .helmetCarriable = m_runtime->EquippedHelmetCarriable(),
                    .hasHelmet = m_runtime->HasEquippedHelmet(),
                    .currentSceneBusy = m_runtime->CurrentActorScene() != 0,
                    .protocol = status
                });
                if (holsterAction == WeaponHolsterAction::SubmitToggle) {
                    const CommandContext holsterContext{ ui, loading, ui.fading, animationAvailable, nowSeconds };
                    if (!SubmitRequest(m_weaponHolster.PendingRequest(), holsterContext, true)) {
                        if (m_weaponHolster.OnToggleRejected(weaponState, nowSeconds) == WeaponHolsterAction::DrawWeapon) {
                            (void)m_runtime->DrawWeapon(true);
                        }
                    }
                    status = m_protocol->GetStatus();
                } else if (holsterAction == WeaponHolsterAction::DrawWeapon) {
                    (void)m_runtime->DrawWeapon(true);
                }
            }

            {
                SP_PROFILE_SCOPE("Tick.PolicyObservation");
                FrameProfiler::Scope scope{ PerfZone::PolicyObservation };
                if (!loading && !ui.pauseFrozen && m_runtime->HasEquippedHelmet() &&
                    !m_runtime->HelmetPresentationExcluded() && m_runtime->VanillaSealed()) {
                    const bool breathable = m_runtime->CanHideHelmet();
                    const bool airlockSealing = m_airlock.Active(nowSeconds);
                    const bool anticipatedSeal = airlockSealing || loadDoorSealing;
                    if (!breathable || (anticipatedSeal && !ensureBlocker() && m_runtime->ReadBodyBusy() == BusyReason::None)) {
                        m_protocol->AbortUnseal();
                        status = m_protocol->GetStatus();
                    }
                    const auto natural = AutoPolicy::NaturalTarget(breathable, anticipatedSeal);
                    const auto effectiveDesired = !automatic && breathable ? status.stable :
                        (areaChanged || !breathable || anticipatedSeal) ? natural : m_autoPolicy.ManualOverride().value_or(natural);
                    const bool wantsChange = effectiveDesired != status.stable && !status.active;
                    const auto busy = wantsChange ? frame.ReadBusy(ensureBlocker(), !IsSealed(effectiveDesired)) : BusyReason::None;
                    const auto action = m_autoPolicy.Update({
                        .now = nowSeconds,
                        .breathable = breathable,
                        .airlockSealing = anticipatedSeal,
                        .busy = busy != BusyReason::None,
                        .areaChanged = areaChanged,
                        .carriable = !wantsChange || m_runtime->EquippedHelmetCarriable(),
                        .animationAvailable = animationAvailable,
                        .current = status.stable,
                        .animating = status.active.has_value(),
                        .mode = m_settings.mode
                    });
                    LogBusy(wantsChange ? busy : BusyReason::None, wantsChange);
                    if (action != AutoAction::None) {
                        const bool sealing = action == AutoAction::AnimateSeal || action == AutoAction::SnapSeal;
                        REX::INFO("[Automatic] action -> {} (breathable={} airlock={} loadDoor={} areaChanged={})",
                            sealing ? "SEALED" : "UNSEALED",
                            breathable, airlockSealing, loadDoorSealing, areaChanged);
                        frame.ApplyAutoAction(action);
                    }
                } else {
                    LogBusy(BusyReason::None, false);
                }
            }

            if (!loading) SP_PROFILE_CALL("Tick.MaintainPresentation", m_runtime->MaintainHelmetPresentation());
            {
                SP_PROFILE_SCOPE("Tick.Protocol");
                FrameProfiler::Scope scope{ PerfZone::ProtocolTick };
                frame.TickProtocol(blocker);
            }
            status = m_protocol->GetStatus();
            if (!loading && m_weaponHolster.Active()) {
                const auto holsterAction = m_weaponHolster.UpdateAfterProtocol({
                    .now = nowSeconds,
                    .weapon = m_runtime->WeaponState(),
                    .aiming = m_runtime->IsAiming(),
                    .blocker = ensureBlocker(false),
                    .pauseFrozen = ui.pauseFrozen,
                    .helmetExcluded = m_runtime->HelmetPresentationExcluded(),
                    .helmetCarriable = m_runtime->EquippedHelmetCarriable(),
                    .hasHelmet = m_runtime->HasEquippedHelmet(),
                    .currentSceneBusy = m_runtime->CurrentActorScene() != 0,
                    .protocol = status
                });
                if (holsterAction == WeaponHolsterAction::DrawWeapon) {
                    (void)m_runtime->DrawWeapon(true);
                }
            }
            {
                FrameProfiler::Scope scope{ PerfZone::HairMaintenance };
                if (!status.photoModeHeld) {
                    SP_PROFILE_CALL("Tick.HairVisibility", m_runtime->TickHairVisibility(loading));
                    SP_PROFILE_CALL("Tick.FirstPersonFade", m_runtime->TickFirstPersonFade(loading));
                    SP_PROFILE_CALL("Tick.Headlamp", m_runtime->TickHeadlamp(nowSeconds, loading));
                }
            }

            {
                SP_PROFILE_SCOPE("Tick.CompanionTick");
                FrameProfiler::Scope scope{ PerfZone::CompanionTick };
                SP_PROFILE_GAUGE("Companion.ActiveCount", static_cast<std::int64_t>(m_companions.size()));
                if (!loading && !ui.pauseFrozen) {
                    if (!m_companions.empty() && m_companionStagger.NeedsProximitySample(status, automatic)) {
                        SP_PROFILE_CALL("Tick.CompanionProximity", SampleCompanionProximity(m_proximityScratch));
                        SP_PROFILE_CALL("Tick.CompanionStagger",
                            m_companionStagger.Observe(nowSeconds, frame.Cell(), status, automatic, m_proximityScratch));
                    } else {
                        m_companionStagger.Observe(nowSeconds, frame.Cell(), status, automatic, {});
                    }
                }
                TickCompanion(nowSeconds, ui, loading, animationAvailable, status);
                m_frameManualCommand.reset();
            }
            // A load screen keeps the last report; a new world starts empty.
            if (!loading) {
                PublishHelmetStates(status);
                PublishFavoriteHelmetState(true);
            }

            if constexpr (Build::kDevTelemetry) {
                if (!loading) {
                    SP_PROFILE_SCOPE("Tick.DevTelemetry");
                    const bool paused = ui.blockingMenu || ui.pauseFrozen || status.photoModeHeld || status.dialogueHeld;
                    const bool motionActive = IsPlayerTelemetryMotionActive(status, *m_runtime);
                    Telemetry::PoseTelemetry::Get().UpdateAutoCapture(motionActive, paused, nowSeconds);
                    if (Telemetry::PoseTelemetry::Get().IsRecording()) {
                        PublishPlayerTelemetry();
                    }
                }
            }
        }
        if (auto notice = Telemetry::PoseTelemetry::Get().TakeHudNotice()) {
            m_runtime->Notify(*notice);
        }

        if (profiler.EndFrame() >= profiler.SpikeThresholdMs()) REX::DEBUG("[Perf] slow frame: {}", profiler.FormatLastFrame());
        if (std::exchange(m_perfResetPending, false)) {
            for (const auto& line : profiler.SummaryLines()) REX::INFO("[Perf] {}", line);
            profiler.Reset();
            REX::INFO("[Perf] counters reset at frame boundary");
        }
        }
        SP_PROFILE_FRAME();
    }

    void RuntimeService::TrackLifecycle(bool loading)
    {
        if (loading || loading != m_wasLoading) m_runtime->InvalidateEquippedHelmet();
        if (loading == m_wasLoading) return;
        m_wasLoading = loading;
        const auto epoch = m_commandEpoch.fetch_add(1, std::memory_order_acq_rel) + 1;
        REX::DEBUG("[Command] lifecycle epoch {} on {} loading", epoch, loading ? "entering" : "leaving");
    }

    void RuntimeService::ReleaseRetiredWorldRefsLocked(bool discardPlayer)
    {
        if (discardPlayer) m_detachedCompanionVisuals.clear();
        for (auto& [id, session] : m_companions) {
            if (discardPlayer) {
                session->DiscardRetiredWorld();
            } else {
                DetachedActorVisuals detached;
                session->DiscardRetiredWorld(&detached);
                if (!detached.Empty()) m_detachedCompanionVisuals.push_back(std::move(detached));
            }
        }
        m_companions.clear();
        m_followingActors.clear();
        m_suppressedCompanions.clear();
        RefreshEquipmentActors();
        if (discardPlayer) {
            if (m_protocol) m_protocol->ResetForLoad();
            if (m_runtime) m_runtime->DiscardRetiredWorld();
        }
    }

    void RuntimeService::ResetWorld(bool retiredWorld)
    {
        ApparelVisibilityHook::ClearAllOverrides();
        PublishFavoriteHelmetState(false);
        ResetPendingFavoriteEquip();
        ResyncMenuStateMask();
        Telemetry::PoseTelemetry::Get().OnWorldReset(retiredWorld ? "retired-world" : "world-reset");
        Grip::ResetWorld();
        ReleaseRetiredWorldRefsLocked(false);
        StarfieldRuntime::CleanupDetachedVisuals(m_detachedCompanionVisuals, retiredWorld);
        m_followers.Reset();
        ResetFollowerWatch();
        {
            std::scoped_lock lock{ m_helmetStateLock };
            m_helmetStates.clear();
        }
        m_companionStagger.Reset();
        m_frameManualCommand.reset();
        m_airlock.Reset();
        m_loadDoor.Reset();
        m_weaponHolster.Reset();
        m_doorPause = {};
        m_autoPolicy.Reset();
        m_place.Reset();
        m_lastPlayerSuitShown = true;
        m_nextCompanionBindAt = 0;
        m_variation.Reset();
        m_protocol->ResetForLoad();
        HelmetAcoustics::ResetCachedState();
        HelmetVisorHUD::ResetCachedState();
        m_runtime->ResetExposureAudio();
        if (retiredWorld) {
            m_runtime->DiscardRetiredWorld();
        } else {
            m_runtime->ResetPresentationForLoad();
            m_runtime->ResetFirstPersonForLoad();
            m_runtime->ResetHelmetSceneAppearance();
            m_runtime->ResetHeadlamp();
            m_runtime->InvalidateEquippedHelmet();
            m_runtime->ResetHairVisibilityForLoad();
            m_runtime->ResetProxyForLoad();
        }
        m_needsReconcile = true;
    }

    bool RuntimeService::CanWaitForWorld(const Command& command)
    {
        const auto* reconcile = std::get_if<ReconcileCommand>(&command);
        return std::holds_alternative<ApplySettingsCommand>(command) || (reconcile && reconcile->origin == ReconcileOrigin::Load);
    }

    void RuntimeService::SuspendWorldCommands()
    {
        if (!m_worldOpen.load(std::memory_order_acquire)) return;
        std::scoped_lock lock{ m_commandLock };
        if (std::exchange(m_worldCommandsOpen, false)) {
            m_worldOpen.store(false, std::memory_order_release);
            std::erase_if(m_commands, [](const CommandEnvelope& entry) { return !CanWaitForWorld(entry.command); });
            m_hasCommands.store(!m_commands.empty(), std::memory_order_release);
        }
    }

    bool RuntimeService::AcceptCommand(const Command& command, bool current)
    {
        if (current || CanWaitForWorld(command)) return true;
        const auto* action = std::get_if<Action>(&command);
        return action && (*action == Action::HelmetDiagnostics || *action == Action::ProtocolDiagnostics ||
            *action == Action::PerfDiagnostics || *action == Action::CompanionDiagnostics);
    }

    bool RuntimeService::DrainCommands(const FrameUIState& ui, bool loading, bool animationAvailable, std::uint64_t epoch, double nowSeconds)
    {
        if (m_worldOpen.load(std::memory_order_acquire) && !m_hasCommands.load(std::memory_order_acquire)) return false;
        m_drainScratch.clear();
        {
            SP_PROFILE_LOCK(std::scoped_lock<std::mutex>, lock, "Lock.CommandQueue", m_commandLock);
            if (epoch != m_commandEpoch.load(std::memory_order_acquire)) return false;
            m_worldCommandsOpen = true;
            m_worldOpen.store(true, std::memory_order_release);
            m_drainScratch.swap(m_commands);
            m_hasCommands.store(false, std::memory_order_release);
        }
        SP_PROFILE_GAUGE("Tick.CommandBatchSize", static_cast<std::int64_t>(m_drainScratch.size()));
        if (m_drainScratch.empty()) return false;
        const CommandContext context{ ui, loading, ui.fading, animationAvailable, nowSeconds };
        for (auto& envelope : m_drainScratch) {
            if (!AcceptCommand(envelope.command, !loading && envelope.epoch == epoch)) {
                REX::DEBUG("[Command] discarded stale or lifecycle-blocked command (kind={})", envelope.command.index());
                continue;
            }
            std::visit([&](auto& value) { Handle(value, context); }, envelope.command);
        }
        m_drainScratch.clear();
        return true;
    }

    bool RuntimeService::SubmitRequest(const Request& value, const CommandContext&, bool fromWeaponHolster)
    {
        if (!fromWeaponHolster && m_weaponHolster.Active() &&
            m_weaponHolster.CurrentState() != ManualWeaponHolster::State::WaitingForToggle) {
            m_weaponHolster.Reset();
        }
        m_runtime->InvalidateEquipmentObservation();
        if (m_runtime->HelmetPresentationExcluded()) return false;
        if (value.kind == RequestKind::Manual) {
            if (!IsSealed(value.target)) m_runtime->RefreshHelmetPresentation();
            if (!IsSealed(value.target) && !m_runtime->CanHideHelmet()) {
                REX::INFO("[Command] manual removal requires confirmed safe air (vanillaSealed={} canHide={})",
                    m_runtime->VanillaSealed().has_value(), m_runtime->CanHideHelmet());
                m_runtime->Notify("EXTERNAL ENVIRONMENT UNSAFE");
                return false;
            }
            if (m_settings.mode == BehaviorMode::Automatic) m_autoPolicy.SetManualOverride(value.target);
        }
        m_protocol->Submit(value);
        if (value.kind == RequestKind::Manual && m_settings.mode == BehaviorMode::Manual && m_settings.companionEnabled) {
            m_frameManualCommand = value;
            // Companions stay governed by their own dialogue guard even when the player toggles during dialogue.
            m_frameManualCommand->allowInDialogue = false;
        }
        return true;
    }

    void RuntimeService::Handle(const Request& value, const CommandContext& context)
    {
        (void)SubmitRequest(value, context, false);
    }

    void RuntimeService::Handle(EquipmentCommand& value, const CommandContext& context)
    {
        if (m_suppressedCompanions.erase(value.actorID) > 0) m_nextCompanionBindAt = 0.0;
        if (value.actorID == kPlayerFormID) HandleEquipmentChange(value, context);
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
            REX::DEBUG("[Follower] event subscriptions ready");
        } else {
            if (!m_followerWatch.AcceptEvent(value.token, std::move(value.actors))) return;
            FrameProfiler::Get().CountFollowerEvent();
        }
        m_nextNativeFollowerAt = 0.0;
        if (!m_nativeFollowers) m_followers.RestartPolling();
    }

    void RuntimeService::Handle(FollowerReport& value, const CommandContext& context)
    {
        if (m_nativeFollowers) return;
        if (m_followers.Accept(value.token, context.nowSeconds))
            ObserveFollowers(std::move(value.members), context.nowSeconds);
    }

    void RuntimeService::Handle(ActivationCommand& value, const CommandContext& context)
    {
        HandleActivation(value, context.fading, context.nowSeconds);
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
            m_autoPolicy.Reset();
            m_airlock.Reset();
            m_loadDoor.Reset();
            if (m_settings.mode != BehaviorMode::Automatic) m_activity.CancelPostCombatHold();
        }
    }

    void RuntimeService::Handle(ReconcileCommand& value, const CommandContext& context)
    {
        if (value.origin == ReconcileOrigin::Load) ResetFollowerWatch();
        if (context.loading) m_needsReconcile = true;
        else ExecuteReconciliation(value.origin);
    }

    void RuntimeService::Handle(FavoriteToggleCommand& value, const CommandContext& context)
    {
        Handle(Action::FavoriteToggle, context, value.formID);
    }

    void RuntimeService::Handle(Action action, const CommandContext& context, std::uint32_t favoriteForm)
    {
        if (context.loading && action != Action::PerfDiagnostics) return;
        if (action == Action::Toggle || action == Action::FavoriteToggle || action == Action::HelmetHold) {
            m_runtime->InvalidateEquipmentObservation();
            // A swap between the click and this frame must not toggle a different helmet.
            if (action == Action::FavoriteToggle && m_runtime->EquippedHelmetForm() != favoriteForm) return;
            if (m_runtime->HelmetPresentationExcluded()) {
                if (action == Action::FavoriteToggle) {
                    REX::DEBUG("[Command] FavoriteToggle silently ignored: excluded (helmet={:08X})", m_runtime->EquippedHelmetForm());
                    return;
                }
                const bool noSuit = m_runtime->HelmetWithoutVisibleSuit();
                REX::INFO("[Command] {} ignored: {} (helmet={:08X})",
                    action == Action::Toggle ? "ToggleManual" : "ToggleHelmetHold",
                    noSuit ? "helmet needs a visible spacesuit" : "integrated suit uses vanilla visibility",
                    m_runtime->EquippedHelmetForm());
                m_runtime->Notify(noSuit ? "HELMET NEEDS A VISIBLE SPACESUIT" : "INTEGRATED SUIT USES VANILLA VISIBILITY");
                return;
            }
        }
        switch (action) {
        case Action::Toggle:
        case Action::FavoriteToggle: {
            if (!m_runtime->HasEquippedHelmet()) {
                if (action == Action::FavoriteToggle) {
                    REX::DEBUG("[Command] FavoriteToggle silently ignored: no equipped helmet");
                    break;
                }
                REX::INFO("[Command] ToggleManual ignored: no equipped helmet");
                m_runtime->Notify("EQUIP A HELMET FIRST");
                break;
            }
            const auto status = m_protocol->GetStatus();
            const auto currentDesired = m_weaponHolster.PendingTarget().value_or(status.desired);
            const auto target = TargetFor(!IsSealed(currentDesired));
            const bool nonCarriable = !m_runtime->EquippedHelmetCarriable();
            const bool allowInDialogue = action == Action::Toggle && m_runtime->InDialogue(context.ui);
            const char* actionName = action == Action::FavoriteToggle ? "FavoriteToggle" : "ToggleManual";
            if (!nonCarriable) {
                if (!IsSealed(target) && target != status.stable) {
                    m_runtime->RefreshHelmetPresentation();
                    if (!m_runtime->CanHideHelmet()) {
                        REX::INFO("[Command] manual removal requires confirmed safe air (vanillaSealed={} canHide={})",
                            m_runtime->VanillaSealed().has_value(), m_runtime->CanHideHelmet());
                        m_runtime->Notify("EXTERNAL ENVIRONMENT UNSAFE");
                        break;
                    }
                }
                const bool canHolster = !context.loading && context.animationAvailable &&
                    !status.active && !status.helmetHoldSceneHandle && !status.pending && !status.redirecting &&
                    m_runtime->CanHolsterForManualToggle(context.ui, allowInDialogue);
                bool handled = false;
                const auto holsterAction = m_weaponHolster.OnManualToggle(target, status.stable, allowInDialogue,
                    m_runtime->WeaponState(), canHolster, context.nowSeconds, handled);
                if (holsterAction == WeaponHolsterAction::SheatheWeapon) {
                    REX::INFO("[Command] {} -> {} (holstering weapon{})",
                        actionName, EnumName(target, kTargetNames), allowInDialogue ? ", dialogue" : "");
                    if (!m_runtime->DrawWeapon(false)) m_weaponHolster.Reset();
                } else if (holsterAction == WeaponHolsterAction::DrawWeapon) {
                    REX::INFO("[Command] {} cancelled pending holster; drawing weapon", actionName);
                    (void)m_runtime->DrawWeapon(true);
                }
                if (handled) break;
            }
            REX::INFO("[Command] {} -> {}{}{}", actionName,
                EnumName(target, kTargetNames), nonCarriable ? " (instant)" : "",
                allowInDialogue ? " (dialogue)" : "");
            (void)SubmitRequest(Request{
                .target = target,
                .kind = RequestKind::Manual,
                .instant = nonCarriable,
                .allowInDialogue = allowInDialogue
            }, context, false);
            if (nonCarriable && m_frameManualCommand) m_frameManualCommand->instant = false;
            break;
        }
        case Action::HelmetHold:
            m_weaponHolster.Reset();
            REX::INFO("[Command] ToggleHelmetHold");
            if (!m_protocol->GetStatus().helmetHoldSceneHandle) {
                if (!m_runtime->HasEquippedHelmet()) {
                    REX::INFO("[Command] helmet hold rejected: no equipped helmet");
                    m_runtime->Notify("EQUIP A HELMET FIRST");
                    break;
                }
                if (!m_runtime->EquippedHelmetCarriable()) {
                    REX::INFO("[Command] helmet hold rejected: helmet {:08X} is not carriable",
                        m_runtime->EquippedHelmetForm());
                    m_runtime->Notify("HELMET HOLD UNAVAILABLE");
                    break;
                }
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
        case Action::PerfDiagnostics: m_perfResetPending = true; break;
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
                REX::INFO("[Companion] no live session; saved binding 00000000");
            }
            REX::INFO("[CompanionDump] end");
            break;
        }
        }
    }

    std::vector<std::uint32_t> RuntimeService::CompanionIDs() const
    {
        std::vector<std::uint32_t> ids;
        ids.reserve(m_companions.size());
        for (const auto& [id, session] : m_companions) ids.push_back(id);
        return ids;
    }

    void RuntimeService::PollAirlock(double nowSeconds)
    {
        SP_PROFILE_SCOPE("Tick.AirlockPoll");
        FrameProfiler::Scope scope{ PerfZone::AirlockPoll };
        const auto ids = m_companions.empty() ? std::vector<std::uint32_t>{} : CompanionIDs();
        const auto sample = AirlockAccess::Read(m_airlock.Cell(), 0, m_airlock.Volume(), ids);
        const bool wasActive = m_airlock.Active(nowSeconds);
        const bool hadProgress = m_airlock.Progress();
        m_airlock.Update(sample.value_or(AirlockSnapshot{}), m_runtime->InSafeAirlockInterior(),
            m_runtime->AtmosphereSafe(), nowSeconds);
        if (wasActive != m_airlock.Active(nowSeconds) || hadProgress != m_airlock.Progress()) {
            REX::DEBUG("[Airlock] active={} progress={} chamber={:08X} outer={:08X}",
                m_airlock.Active(nowSeconds), m_airlock.Progress(), m_airlock.Volume(), m_airlock.OutsideDoor());
        }
    }

    void RuntimeService::PollLoadDoor(std::uint32_t cell, bool fading, double nowSeconds)
    {
        if (!m_loadDoor.PendingOrActive()) return;
        SP_PROFILE_SCOPE("Tick.LoadDoorPoll");
        auto* door = RE::TESForm::LookupByID<RE::TESObjectREFR>(m_loadDoor.Door());
        const bool present = door && !door->IsDisabled() && !door->IsDeleted() &&
            door->parentCell && door->parentCell->IsAttached() && ReferenceState::Is3DLoaded(*door);
        const std::int32_t openState = present ? ReferenceState::GetOpenState(*door) : 0;
        const bool wasActive = m_loadDoor.Active(nowSeconds);
        const auto prevState = m_loadDoor.CurrentState();
        const auto trackedDoor = m_loadDoor.Door();
        m_loadDoor.Observe(cell, m_settings.mode == BehaviorMode::Automatic,
            present, openState, fading, nowSeconds);
        if (prevState != m_loadDoor.CurrentState()) {
            if (m_loadDoor.Active(nowSeconds)) {
                REX::INFO("[LoadDoor] outward seal started door={:08X} cell={:08X} openState={} companions={}",
                    m_loadDoor.Door(), m_loadDoor.Cell(), openState, m_loadDoor.Companions().size());
            } else {
                REX::DEBUG("[LoadDoor] {} door={:08X} openState={} fading={}",
                    wasActive ? "outward seal ended" : "fast or blocked door skipped", trackedDoor, openState, fading);
            }
        }
    }

    void RuntimeService::HandleActivation(const ActivationCommand& command, bool fading, double nowSeconds)
    {
        SP_PROFILE_SCOPE("Airlock.Activation");
        if (m_settings.mode != BehaviorMode::Automatic || m_airlock.Active(nowSeconds) || !m_runtime->AtmosphereSafe()) return;
        auto* reference = RE::TESForm::LookupByID<RE::TESObjectREFR>(command.formID);
        auto* player = RE::PlayerCharacter::GetSingleton();
        const auto base = reference ? reference->GetBaseObject() : nullptr;
        const auto cell = m_place.Current().cell;
        if (!base || !base->Is(RE::FormType::kDOOR) || reference->IsDisabled() || reference->IsDeleted() ||
            !player || !cell || !player->parentCell || player->parentCell->formID != cell ||
            !reference->parentCell || !reference->parentCell->IsAttached()) return;
        if ((player->parentCell->IsInterior() || reference->parentCell->IsInterior()) &&
            reference->parentCell != player->parentCell) return;
        if (!(player->data.location.GetSquaredDistance(reference->data.location) <= 144.0F)) return;

        if (m_runtime->InSafeAirlockInterior()) {
            const auto ids = m_companions.empty() ? std::vector<std::uint32_t>{} : CompanionIDs();
            const auto sample = AirlockAccess::Read(cell, command.formID, 0, ids);
            if (sample && m_airlock.TryStart(cell, command.formID, *sample,
                m_runtime->IsAirlockExteriorExposed(sample->outsideDoor), true, nowSeconds)) {
                m_loadDoor.Reset();
                REX::INFO("[Airlock] outward cycle started chamber={:08X} outer={:08X} companions={}",
                    m_airlock.Volume(), m_airlock.OutsideDoor(), m_airlock.Companions().size());
                return;
            }
        }

        if (fading || m_loadDoor.Active(nowSeconds) || !ReferenceState::Is3DLoaded(*reference) ||
            ReferenceState::IsLocked(*reference) || ReferenceState::IsDoorInaccessible(*reference)) return;
        if (!m_runtime->IsLoadDoorDestinationExposed(*reference)) return;
        const auto openState = ReferenceState::GetOpenState(*reference);
        std::vector<std::uint32_t> nearbyCompanions;
        for (const auto& [id, session] : m_companions) {
            if (!session || !session->Automatic()) continue;
            if (m_followers.StateFor(id, nowSeconds) != FollowerState::Following) continue;
            auto* comp = session->LoadedActor();
            if (!comp || !comp->parentCell || comp->parentCell->formID != cell) continue;
            if (comp->data.location.GetSquaredDistance(reference->data.location) <= 400.0F ||
                comp->data.location.GetSquaredDistance(player->data.location) <= 400.0F) {
                nearbyCompanions.push_back(id);
            }
        }
        if (m_loadDoor.TryArm(cell, command.formID, std::move(nearbyCompanions), openState, fading, nowSeconds)) {
            if (m_loadDoor.Active(nowSeconds)) {
                REX::INFO("[LoadDoor] outward seal started door={:08X} cell={:08X} openState={} companions={}",
                    m_loadDoor.Door(), m_loadDoor.Cell(), openState, m_loadDoor.Companions().size());
            } else {
                REX::DEBUG("[LoadDoor] awaiting door open door={:08X} cell={:08X} openState={} companions={}",
                    m_loadDoor.Door(), m_loadDoor.Cell(), openState, m_loadDoor.Companions().size());
            }
        }
    }

    void RuntimeService::LogBusy(BusyReason busy, bool wantsChange)
    {
        if (busy == m_loggedBusy) return;
        if (busy != BusyReason::None) REX::INFO("[Automatic] waiting for a clean moment: {}", EnumName(busy, kBusyNames));
        else if (wantsChange) REX::DEBUG("[Automatic] clean moment after {}", EnumName(m_loggedBusy, kBusyNames));
        m_loggedBusy = busy;
    }

    std::pair<bool, std::string> RuntimeService::RecoverCompanionVisibility()
    {
        std::scoped_lock lock{ m_protocolLock };
        if (!HasPlayerWorld() || !m_worldOpen.load(std::memory_order_acquire) ||
            m_worldResetPending.load(std::memory_order_acquire) || SampleFrameUI().loading) {
            return { false, "Load a save and stand beside the affected companion." };
        }

        auto* player = RE::PlayerCharacter::GetSingleton();
        FollowerMembers confirmed;
        const auto roster = FollowerRoster::Read(confirmed);
        // If a distant handle is unloaded, the roster still reports locally confirmed actors.
        const auto& members = roster ? *roster : confirmed;
        RE::Actor* target{};
        for (const auto& [id, state] : members) {
            if (state != FollowerState::Following && state != FollowerState::Waiting) continue;
            auto* actor = RE::TESForm::LookupByID<RE::Actor>(id);
            if (!actor || actor == player || actor->parentCell != player->parentCell || actor->IsDead() ||
                !(actor->data.location.GetSquaredDistance(player->data.location) <= 9.0F)) continue;
            const auto* npc = actor->GetNPC();
            const auto* race = npc ? npc->GetRace() : nullptr;
            const auto* name = race ? race->GetFormEditorID() : nullptr;
            if (!name || std::string_view{ name } != "HumanRace") continue;
            if (target) return { false, "Several human companions are within 3 m. Stand beside just the one to recover." };
            target = actor;
        }
        if (!target) return { false, "Stand within 3 m of an active human companion and try again." };

        const char* fullName = target->GetNPC()->GetFullName();
        const std::string_view name = fullName && *fullName ? fullName : "Companion";
        PresentationState::Companions pending;
        std::uint64_t epoch{};
        if (PresentationPersistence::TakeLegacyCompanions(pending, epoch)) {
            if (const auto it = pending.find(target->formID); it != pending.end()) {
                if (!StarfieldRuntime::MigrateLegacyActorValues(*target, it->second.bits, true))
                    return { false, std::format("Could not read the saved visibility settings for {}. Try again.", name) };
                (void)PresentationPersistence::ClearLegacyCompanion(target->formID, epoch);
                return { true, std::format("Processed the saved visibility settings for {}.", name) };
            }
        }
        switch (StarfieldRuntime::RecoverUnrecordedCompanionVisibility(*target)) {
        case StarfieldRuntime::RecoveryResult::Recovered:
            return { true, std::format("Cleared the forced spacesuit and hidden helmet for {}.", name) };
        case StarfieldRuntime::RecoveryResult::NoMatch:
            return { true, std::format("{} does not have both visibility overrides. No changes made.", name) };
        case StarfieldRuntime::RecoveryResult::StillOverridden:
            return { false, std::format("Tried to clear both overrides for {}. Could not verify that both are off.", name) };
        default:
            return { false, std::format("Could not read visibility settings for {}. Try again.", name) };
        }
    }

    void RuntimeService::MigrateLegacyCompanions()
    {
        if (!PresentationPersistence::HasLegacyCompanions()) return;
        PresentationState::Companions pending;
        std::uint64_t epoch{};
        if (!PresentationPersistence::TakeLegacyCompanions(pending, epoch)) return;
        for (const auto& [actorID, state] : pending) {
            auto* actor = RE::TESForm::LookupByID<RE::Actor>(actorID);
            if (!actor || !actor->parentCell || !actor->parentCell->IsAttached()) continue;
            if (StarfieldRuntime::MigrateLegacyActorValues(*actor, state.bits, true)) {
                (void)PresentationPersistence::ClearLegacyCompanion(actorID, epoch);
            }
        }
    }

    void RuntimeService::BindCompanion(std::uint32_t actorID, bool automatic)
    {
        SP_PROFILE_SCOPE("Companion.Bind");
        if (m_companions.contains(actorID)) return;
        auto* actor = actorID && actorID != kPlayerFormID ? RE::TESForm::LookupByID<RE::Actor>(actorID) : nullptr;
        if (!actor) {
            if (!automatic) REX::WARN("[Companion] actor {:08X} is unavailable", actorID);
            return;
        }
        if (automatic) {
            const auto loaded = actor->loadedData.LockRead();
            if (!*loaded || !(*loaded)->data3D) return;
        }
        auto* npc = actor->GetNPC();
        auto* race = npc ? npc->GetRace() : nullptr;
        const auto* raceName = race ? race->GetFormEditorID() : nullptr;
        if (actor->IsDead() || !raceName || std::string_view{ raceName } != "HumanRace") {
            REX::WARN("[Companion] {:08X} is not a living human reference", actorID);
            if (automatic) m_suppressedCompanions.insert(actorID);
            return;
        }
        // Only animate companions when Starfield or installed mods already show
        // their spacesuit. Suppress followers without an equipped spacesuit body
        // until a TESEquipEvent arrives; leave suit-hidden followers unsuppressed
        // so they enroll as soon as Starfield or a mod shows their suit.
        const auto check = StarfieldRuntime::CheckCompanionSuitForBind(*actor);
        if (check == CompanionSuitBindCheck::NoSpacesuitBody) {
            if (automatic) m_suppressedCompanions.insert(actorID);
            else REX::WARN("[Companion] {:08X} binding rejected: no spacesuit body equipped", actorID);
            return;
        }
        if (check != CompanionSuitBindCheck::Allowed) {
            if (!automatic) REX::INFO("[Companion] {:08X} binding skipped: spacesuit currently hidden by Starfield or mods", actorID);
            return;
        }
        auto session = std::make_unique<CompanionSession>(m_settings, m_variation, actor, automatic);
        if (!session->Initialize()) {
            REX::WARN("[Companion] {:08X} binding rejected; requires loaded 3D and a carriable standalone helmet", actorID);
            if (automatic) m_suppressedCompanions.insert(actorID);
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
        } else {
            it->second->RequestState(command.sealed);
        }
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
        if (nowSeconds >= m_nextNativeFollowerAt) {
            SP_PROFILE_SCOPE("Companion.FollowerRead");
            FrameProfiler::Scope scope{ PerfZone::FollowerRead };
            FrameProfiler::Get().CountFollowerRead();
            FollowerMembers confirmed;
            auto native = FollowerRoster::Read(confirmed);
            m_followers.ObservePartial(std::move(confirmed), nowSeconds);
            m_nextNativeFollowerAt = nowSeconds + (!native ? 0.25 : m_followerWatch.ReadInterval());
            if (native.has_value() != m_nativeFollowers) {
                m_followers.RestartPolling();
                REX::DEBUG("[Follower] roster source -> {}", native ? "native" : "Papyrus");
                m_nativeFollowers = native.has_value();
            }
            if (native) ObserveFollowers(std::move(native), nowSeconds);
            else RefreshFollowingActors(nowSeconds);
        }
        if (m_nativeFollowers) return;
        const auto token = m_followers.Poll(nowSeconds);
        if (!token) return;
        if (!DispatchStatic("SuitProtocolFollowers", "Poll", *token)) m_followers.Undeliverable(*token, nowSeconds);
        if (m_followers.TakeSilentWarning()) {
            REX::WARN("[Follower] SuitProtocolFollowers.Poll failed or went unanswered {} times in a row", FollowerDiscovery::kSilentPolls);
        }
    }

    void RuntimeService::RefreshEquipmentActors()
    {
        std::vector<std::uint32_t> actors;
        actors.reserve(m_followingActors.size() + m_companions.size());
        for (const auto id : m_followingActors) actors.push_back(id);
        for (const auto& [id, session] : m_companions) {
            if (!std::ranges::contains(actors, id)) actors.push_back(id);
        }
        const bool nonEmpty = !actors.empty();
        m_equipmentActors.store(nonEmpty ?
            std::make_shared<const std::vector<std::uint32_t>>(std::move(actors)) : nullptr, std::memory_order_release);
        m_hasEquipmentActors.store(nonEmpty, std::memory_order_release);
    }

    void RuntimeService::ObserveFollowers(FollowerSnapshot members, double now)
    {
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

    void RuntimeService::SampleCompanionProximity(std::vector<FollowerProximity>& out) const
    {
        out.clear();
        auto* player = m_runtime ? m_runtime->GetActor() : nullptr;
        if (!player || m_companions.empty()) return;
        if (out.capacity() < m_companions.size()) out.reserve(m_companions.size());
        const auto& pLoc = player->data.location;
        const float pHeading = player->data.angle.z;
        // Starfield data.angle.z increases clockwise from +Y (North): forward = (+sin h, +cos h).
        const float fwdX = std::sin(pHeading);
        const float fwdY = std::cos(pHeading);
        for (const auto& [id, session] : m_companions) {
            auto* comp = session ? session->LoadedActor() : nullptr;
            if (!comp) continue;
            const float dx = comp->data.location.x - pLoc.x;
            const float dy = comp->data.location.y - pLoc.y;
            const float dz = comp->data.location.z - pLoc.z;
            const float horizSq = dx * dx + dy * dy;
            const float dist = std::sqrt(horizSq + dz * dz);
            const bool inLos = std::isfinite(pHeading) && std::abs(dz) <= 5.0F &&
                horizSq >= 0.04F && horizSq <= 625.0F &&
                ((dx * fwdX + dy * fwdY) / std::sqrt(horizSq)) >= 0.34202014F;
            out.push_back(FollowerProximity{ .actorID = id, .distanceM = dist, .inLineOfSight = inLos });
        }
    }

    void RuntimeService::TickCompanion(double nowSeconds, const FrameUIState& ui, bool loading, bool animationAvailable,
        const Status& player)
    {
        const bool enabled = m_settings.companionEnabled;
        if (loading) {
            m_followers.Reset();
            m_nextNativeFollowerAt = 0.0;
        } else if (enabled) PollFollower(nowSeconds);
        if (!loading && m_runtime->VanillaSealed()) {
            const bool playerSuitShown = m_runtime->SuitShown();
            if (playerSuitShown != m_lastPlayerSuitShown) {
                m_lastPlayerSuitShown = playerSuitShown;
                m_nextCompanionBindAt = 0.0;
            }
        }
        if (!loading && nowSeconds >= m_nextCompanionBindAt) {
            m_nextCompanionBindAt = nowSeconds + 1.0;
            MigrateLegacyCompanions();
            if (enabled) {
                for (const auto id : m_followingActors)
                    if (!m_suppressedCompanions.contains(id) &&
                        m_followers.StateFor(id, nowSeconds) == FollowerState::Following) BindCompanion(id, true);
            }
        }
        if (m_companions.empty()) return;

        m_manualRanksScratch.clear();
        const bool needManualRanks = !loading && m_companions.size() > 1 && m_settings.mode == BehaviorMode::Manual &&
            ((m_frameManualCommand && !m_frameManualCommand->instant) ||
                std::ranges::any_of(m_companions, [](const auto& entry) {
                    return entry.second && entry.second->NeedsManualFollowRank();
                }));
        if (needManualRanks) {
            SampleCompanionProximity(m_proximityScratch);
            SortFollowersByProximity(m_proximityScratch);
            if (m_manualRanksScratch.capacity() < m_proximityScratch.size()) {
                m_manualRanksScratch.reserve(m_proximityScratch.size());
            }
            for (std::size_t i = 0; i < m_proximityScratch.size(); ++i) {
                m_manualRanksScratch.emplace_back(m_proximityScratch[i].actorID, i);
            }
        }
        const auto manualRankFor = [&](std::uint32_t id) noexcept -> std::size_t {
            for (const auto& [actorId, rank] : m_manualRanksScratch) {
                if (actorId == id) return rank;
            }
            return 0;
        };
        const bool playerExposedExterior = !loading && m_place.Current().valid && m_place.Current().exterior &&
            m_runtime->HasPresentationSample() && !m_runtime->AtmosphereSafe() && !m_runtime->HasAirlockInteriorKeyword();
        for (auto it = m_companions.begin(); it != m_companions.end();) {
            const auto& [id, session] = *it;
            const auto state = m_followers.StateFor(id, nowSeconds);
            const bool awaitingActor = session->AwaitingRoster(nowSeconds, enabled, loading, state);
            if (session->Automatic() && !loading && !awaitingActor && (!enabled || state != FollowerState::Following)) {
                session->RequestRelease(enabled && state == FollowerState::Unavailable ?
                    CompanionReleaseReason::RosterUnavailable : CompanionReleaseReason::SelectionChanged);
            }
            const bool airlockSealing = m_airlock.Active(nowSeconds) && std::ranges::contains(m_airlock.Companions(), id);
            const bool loadDoorSealing = !loading && m_loadDoor.Active(nowSeconds) && std::ranges::contains(m_loadDoor.Companions(), id);
            const std::size_t rank = manualRankFor(id);
            session->Tick(nowSeconds, ui, loading || awaitingActor, animationAvailable,
                m_companionStagger, rank, airlockSealing, loadDoorSealing, state, player, m_frameManualCommand,
                m_place.Current(), playerExposedExterior, m_autoPolicy.ManualOverride());
            if (session->ReleaseComplete()) {
                if (session->SuppressedActorAfterRelease()) m_suppressedCompanions.insert(id);
                m_variation.Forget(id);
                it = m_companions.erase(it);
                RefreshEquipmentActors();
            } else ++it;
        }
    }

    void RuntimeService::ExecuteReconciliation(ReconcileOrigin origin, bool animationAvailable, bool fading)
    {
        SP_PROFILE_SCOPE("Tick.Reconciliation");
        FrameProfiler::Scope scope{ PerfZone::Reconciliation };
        m_runtime->ResetHeadlamp();
        m_runtime->InvalidateEquippedHelmet();
        m_runtime->RefreshHelmetPresentation();
        if (origin == ReconcileOrigin::Load && m_settings.mode == BehaviorMode::Manual && !m_runtime->HasPresentationSample()) {
            // Don't replace a saved stow with a seal while the first mask is unavailable.
            m_needsReconcile = true;
            return;
        }
        const bool excluded = m_runtime->HelmetPresentationExcluded();
        const bool carriable = m_runtime->EquippedHelmetCarriable();
        bool stageStowToHead = false;
        if (origin == ReconcileOrigin::FavoriteEquip && !excluded && carriable && animationAvailable && !fading) {
            stageStowToHead = ShouldStageFavoriteEquip({
                .excluded = excluded,
                .carriable = carriable,
                .animationAvailable = animationAvailable,
                .fading = fading,
                .breathable = m_runtime->CanHideHelmet(),
                .blocker = m_runtime->TransitionBlocker(0),
                .bodyBusy = m_runtime->ReadBodyBusy()
            });
        }
        const bool snapFavoriteSeal = origin == ReconcileOrigin::FavoriteEquip && !excluded && !stageStowToHead;
        REX::INFO("[Command] {} (helmet={:08X} excluded={} integrated={} suitShown={} carriable={}{})",
            origin == ReconcileOrigin::Load ? "LoadReconciliation"
                : (origin == ReconcileOrigin::FavoriteEquip ? "FavoriteEquipReconciliation" : "ForceReconciliation"),
            m_runtime->EquippedHelmetForm(), excluded,
            m_runtime->EquippedIntegratedSuit(), !m_runtime->HelmetWithoutVisibleSuit(),
            carriable,
            origin == ReconcileOrigin::FavoriteEquip ? (stageStowToHead ? " stage=stow" : " stage=snap") : "");
        std::optional<TargetState> forced;
        if (stageStowToHead) {
            forced = TargetState::Unsealed;
        } else if (snapFavoriteSeal) {
            forced = TargetState::Sealed;
        } else if ((origin == ReconcileOrigin::Load || m_excluded) && !excluded &&
                   m_runtime->HasEquippedHelmet() && m_runtime->HasPresentationSample()) {
            // The entire suit may have been hidden on the first frame of a load.
            forced = PlayerLoadTarget(m_settings.mode, PresentationPersistence::GetManualHelmet(), m_runtime->CanHideHelmet());
        } else if (m_settings.mode == BehaviorMode::Automatic && m_runtime->VanillaSealed() && !m_runtime->CanHideHelmet()) {
            forced = TargetState::Sealed;
        }
        m_protocol->Reconcile(forced);
        if (origin == ReconcileOrigin::Load) m_needsReconcile = false;
        m_runtime->SyncPlayerHelmetAcoustics(true);
        m_autoPolicy.Reset();
        m_airlock.Reset();
        m_loadDoor.Reset();
        m_weaponHolster.Reset();
        m_activity.Reset();
        m_place.Set(m_runtime->ReadPlace());
        m_excluded = excluded;
        PublishFavoriteHelmetState(true);
        if (stageStowToHead) {
            if (m_settings.mode == BehaviorMode::Automatic) m_autoPolicy.SetManualOverride(TargetState::Sealed);
            m_protocol->Submit(Request{ .target = TargetState::Sealed, .kind = RequestKind::Manual, .instant = false });
        } else if (snapFavoriteSeal && m_settings.mode == BehaviorMode::Automatic) {
            m_autoPolicy.SetManualOverride(TargetState::Sealed);
        }
    }

    void RuntimeService::HandleEquipmentChange(const EquipmentCommand& command, const CommandContext& context)
    {
        // Re-read actual gear, including material instances. An unrelated equip
        // must preserve the hand/grip selection already visible in an owned scene.
        const auto previousHelmet = m_runtime->EquippedHelmetForm();
        const bool previousExcluded = m_runtime->HelmetPresentationExcluded();
        m_runtime->InvalidateEquipmentObservation();
        if (command.equipped && RE::TESForm::LookupByID<RE::TESObjectWEAP>(command.formID)) {
            m_weaponHolster.Reset();
            const auto status = m_protocol->GetStatus();
            if (status.active || status.helmetHoldSceneHandle) {
                REX::INFO("[Runtime] player equipped weapon {:08X}; interrupting helmet presentation", command.formID);
            } else {
                REX::DEBUG("[Runtime] player equipped weapon {:08X}", command.formID);
            }
            m_protocol->Interrupt(InterruptReason::EquipmentChanged, false);
            return;
        }
        if (!RE::TESForm::LookupByID<RE::TESObjectARMO>(command.formID)) return;
        HelmetAcoustics::ResetCachedState();
        const auto equippedHelmet = m_runtime->EquippedHelmetForm();
        const bool excluded = m_runtime->HelmetPresentationExcluded();
        // Swapping Helmet A -> favorited Helmet B emits (A, unequipped) before (B, equipped),
        // while live inventory already has B equipped. Defer to the in-flight equip event
        // so we don't reconcile B twice or flash it on the head for a frame.
        if (!command.equipped && equippedHelmet != 0 && HasPendingFavoriteEquip(equippedHelmet, context.nowSeconds)) {
            REX::DEBUG("[Runtime] deferring unequip {:08X} for pending favorite equip {:08X}",
                command.formID, equippedHelmet);
            return;
        }
        const bool favoriteEquip = command.equipped && equippedHelmet != 0 &&
            command.formID == equippedHelmet &&
            ConsumeFavoriteEquip(equippedHelmet, context.nowSeconds);
        if (favoriteEquip) {
            REX::INFO("[Runtime] player equipped favorited helmet {:08X}; reconciling", command.formID);
            m_runtime->DestroyProxy();
            ExecuteReconciliation(ReconcileOrigin::FavoriteEquip, context.animationAvailable, context.fading);
        } else if (command.formID == equippedHelmet || command.formID == previousHelmet ||
            equippedHelmet != previousHelmet || excluded != previousExcluded ||
            (!command.equipped && equippedHelmet == 0)) {
            REX::INFO("[Runtime] player helmet equipment changed {:08X}; reconciling", command.formID);
            m_runtime->DestroyProxy();
            ExecuteReconciliation(ReconcileOrigin::Forced);
        } else {
            m_runtime->SyncPlayerHelmetAcoustics(true);
        }
    }

    void RuntimeService::OnSceneEvent(const OSF::API::OSFSceneEvent* event, void* context)
    {
        if (!event || event->size < sizeof(OSF::API::OSFSceneEvent) || !context) return;
        auto& self = *static_cast<RuntimeService*>(context);
        try {
            SP_PROFILE_SCOPE("Event.SceneEvent");
            SP_PROFILE_LOCK(std::scoped_lock<std::recursive_mutex>, lock, "Lock.Protocol", self.m_protocolLock);
            if (self.m_worldResetPending.load(std::memory_order_acquire) || !HasPlayerWorld()) return;
            FrameProfiler::Scope scope{ PerfZone::SceneEvent };
            const bool mayBePlayer = !event->actor || event->actor == self.m_runtime->GetActor();
            if (mayBePlayer && self.m_protocol && !self.m_needsReconcile &&
                self.m_runtime->HandleHelmetSceneEvent(*event, self.m_needsReconcile)) {
                if constexpr (Build::kDevTelemetry) {
                    if (event->eventType != OSF::API::SceneEventType::kSceneEnd &&
                        IsPlayerTelemetryMotionActive(self.m_protocol->GetStatus(), *self.m_runtime)) {
                        Telemetry::PoseTelemetry::Get().UpdateAutoCapture(true, false, Util::NowSeconds());
                    }
                }
                if (event->eventType == OSF::API::SceneEventType::kCue) {
                    const char* cue = event->cue ? event->cue : "";
                    self.m_protocol->OnCue(event->sceneHandle, cue);
                    if (Telemetry::PoseTelemetry::Get().IsRecording()) {
                        Telemetry::PoseTelemetry::Get().NoteEvent(cue);
                        self.PublishPlayerTelemetry();
                    }
                } else if (event->eventType == OSF::API::SceneEventType::kNodeTransition) {
                    self.m_protocol->OnNodeTransition(event->sceneHandle);
                    if (Telemetry::PoseTelemetry::Get().IsRecording()) {
                        Telemetry::PoseTelemetry::Get().NoteEvent(
                            event->node && event->node[0] ? std::string("node:") + event->node : std::string("node_transition"));
                        self.PublishPlayerTelemetry();
                    }
                } else if (event->eventType == OSF::API::SceneEventType::kSceneEnd) {
                    self.m_protocol->OnSceneEnd(event->sceneHandle, SceneEndCompleted(*event));
                    SP_PROFILE_HOST_SCENE_END("player");
                    if (Telemetry::PoseTelemetry::Get().IsRecording()) {
                        Telemetry::PoseTelemetry::Get().NoteEvent("scene_end");
                        self.PublishPlayerTelemetry();
                    }
                }
                // A save can start between a synchronous commit cue and the next frame.
                if (self.m_settings.mode == BehaviorMode::Manual && !self.m_worldResetPending.load(std::memory_order_acquire)) {
                    PresentationPersistence::SetManualHelmet(SavedManualHelmet(self.m_protocol->GetStatus()));
                }
                return;
            }
            if (event->actor) {
                const auto it = self.m_companions.find(event->actor->formID);
                if (it != self.m_companions.end()) (void)it->second->OnSceneEvent(*event);
            } else {
                for (auto& [id, session] : self.m_companions) {
                    if (session->OnSceneEvent(*event)) break;
                }
            }
        } catch (const std::exception& e) {
            REX::ERROR("[Runtime] helmet scene callback failed: {}", e.what());
        } catch (...) {
            REX::ERROR("[Runtime] helmet scene callback failed");
        }
    }

    void RuntimeService::PublishPlayerTelemetry()
    {
        if (!m_runtime || !m_protocol) return;
        Telemetry::RuntimeSnapshot snapshot{};
        const RE::BGSModelNode* playerModel = nullptr;
        m_runtime->FillTelemetrySnapshot(m_protocol->GetStatus(), snapshot, playerModel);
        Telemetry::PoseTelemetry::Get().PublishRuntimeState(snapshot, playerModel);
    }

    void RuntimeService::PublishHelmetStates(const Status& player)
    {
        m_helmetStateScratch.clear();
        const bool equipped = m_runtime->HasEquippedHelmet();
        const bool handled = equipped && !m_runtime->HelmetPresentationExcluded();
        m_helmetStateScratch.emplace_back(kPlayerFormID, ReportHelmetState(player, handled));
        if (!m_needsReconcile && m_runtime->HasPresentationSample()) {
            if (m_settings.mode != BehaviorMode::Manual || !equipped || m_runtime->EquippedIntegratedSuit()) {
                PresentationPersistence::SetManualHelmet(ManualHelmet::Unset);
            } else if (handled && player.phase != Phase::Reconciling) {
                PresentationPersistence::SetManualHelmet(SavedManualHelmet(player));
            }
        }
        for (const auto& [id, session] : m_companions) m_helmetStateScratch.emplace_back(id, session->HelmetState());
        std::scoped_lock lock{ m_helmetStateLock };
        m_helmetStates.swap(m_helmetStateScratch);
    }

    HelmetStateReport RuntimeService::HelmetState(std::uint32_t actorID) const
    {
        std::scoped_lock lock{ m_helmetStateLock };
        const auto it = std::ranges::find(m_helmetStates, actorID, [](const auto& entry) { return entry.first; });
        return it == m_helmetStates.end() ? HelmetStateReport{} : it->second;
    }

    void RuntimeService::LogProtocolDiagnostics()
    {
        const double nowSeconds = Util::NowSeconds();
        const auto status = m_protocol->GetStatus();
        const auto blocker = m_runtime->TransitionBlocker(status.OwnedSceneHandle());
        if (blocker == InterruptReason::Menu) m_protocolDiagnosticsFollowup = true;
        const auto manualOverride = m_autoPolicy.ManualOverride();

        REX::INFO("[ProtocolDump] phase={} stable={} desired={} visual={} breathable={} mode={} override={} active={} "
            "helmetHold={} holdHandle={} dialogueHeld={} photoModeHeld={}", EnumName(status.phase, kPhaseNames), EnumName(status.stable, kTargetNames),
            EnumName(status.desired, kTargetNames), EnumName(TargetFor(m_runtime->VisualSealed()), kTargetNames),
            m_runtime->CanHideHelmet(), EnumName(m_settings.mode, kModeNames),
            manualOverride ? EnumName(*manualOverride, kTargetNames) : "NONE",
            status.active.has_value(), status.holdingHelmet, status.helmetHoldSceneHandle, status.dialogueHeld, status.photoModeHeld);
        for (const auto& [label, request] : { std::pair{ "active", &status.active }, std::pair{ "pending", &status.pending } }) {
            if (!*request) REX::INFO("[ProtocolDump] {}=NONE", label);
            else REX::INFO("[ProtocolDump] {} target={} kind={} instant={}", label, EnumName((*request)->target, kTargetNames),
                EnumName((*request)->kind, kRequestKindNames), (*request)->instant);
        }
        if (status.active) REX::INFO("[ProtocolDump] active handle={} committed={} carrier={} commitLocked={} redirecting={}",
            status.sceneHandle, status.committed, static_cast<int>(status.carrier), status.commitLocked, status.redirecting);
        REX::INFO("[AirlockDump] chamber={:08X} outer={:08X} cell={:08X} active={} progress={} companions={} safeInside={}",
            m_airlock.Volume(), m_airlock.OutsideDoor(), m_airlock.Cell(), m_airlock.Active(nowSeconds), m_airlock.Progress(),
            m_airlock.Companions().size(), m_runtime->InSafeAirlockInterior());
        REX::INFO("[LoadDoorDump] door={:08X} cell={:08X} state={} active={} companions={}",
            m_loadDoor.Door(), m_loadDoor.Cell(), static_cast<int>(m_loadDoor.CurrentState()),
            m_loadDoor.Active(nowSeconds), m_loadDoor.Companions().size());
        REX::INFO("[ProtocolDump] availability={} blocker={} loading={} animation={} combat={} combatHoldUntil={:.3f} carriable={} fitted={} cell={:08X}",
            blocker ? "BLOCKED" : "AVAILABLE", blocker ? EnumName(*blocker, kInterruptReasonNames) : "NONE",
            m_runtime->IsLoading(), m_runtime->AnimationAvailable(), m_activity.InCombat(), m_activity.HoldUntil(),
            m_runtime->EquippedHelmetCarriable(), m_runtime->EquippedHelmetFitted(), m_place.Current().cell);
    }

    RE::BSEventNotifyControl RuntimeService::ProcessEvent(const RE::TESLoadGameEvent&, RE::BSTEventSource<RE::TESLoadGameEvent>*)
    {
        SP_PROFILE_SCOPE("Event.LoadGame");
        Enqueue(ReconcileCommand{ ReconcileOrigin::Load });
        return RE::BSEventNotifyControl::kContinue;
    }

    RE::BSEventNotifyControl RuntimeService::ProcessEvent(const RE::TESEquipEvent& event, RE::BSTEventSource<RE::TESEquipEvent>*)
    {
        SP_PROFILE_SCOPE("Event.Equip");
        const auto* actor = event.actor.get();
        const auto actorID = actor ? actor->formID : 0;
        if (actorID != kPlayerFormID) {
            if (!m_hasEquipmentActors.load(std::memory_order_acquire)) return RE::BSEventNotifyControl::kContinue;
            const auto members = m_equipmentActors.load(std::memory_order_acquire);
            if (!members || !std::ranges::contains(*members, actorID)) return RE::BSEventNotifyControl::kContinue;
        }
        Enqueue(EquipmentCommand{ actorID, event.baseObject, event.equipped });
        return RE::BSEventNotifyControl::kContinue;
    }

    RE::BSEventNotifyControl RuntimeService::ProcessEvent(const RE::TESActorActivatedRefEvent& event, RE::BSTEventSource<RE::TESActorActivatedRefEvent>*)
    {
        SP_PROFILE_SCOPE("Event.Activate");
        if (event.actor.get() == RE::PlayerCharacter::GetSingleton() && event.target) Enqueue(ActivationCommand{ event.target->GetFormID() });
        return RE::BSEventNotifyControl::kContinue;
    }
}
