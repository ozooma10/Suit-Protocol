#include "RuntimeService.h"

#include "Integration/OSFEngineAPI.h"
#include "Integration/PresentationPersistence.h"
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
		[[nodiscard]] const char* EnumName(
			Enum a_value, const std::array<const char*, Size>& a_names)
		{
			const auto index = static_cast<std::size_t>(a_value);
			return index < a_names.size() ? a_names[index] : "INVALID";
		}

		constexpr std::array kTargetNames{
			"UNSEALED", "SEALED"
		};
		constexpr std::array kEnvironmentNames{
			"UNKNOWN", "BREATHABLE", "EXPOSED"
		};
		constexpr std::array kEnvironmentSourceNames{
			"UNKNOWN", "EXPLICIT", "NOT_SEALED_KEYWORD",
			"PLANET_ATMOSPHERE", "VANILLA_POLICY"
		};
		constexpr std::array kModeNames{
			"AUTOMATIC", "MANUAL"
		};
		constexpr std::array kDeferralNames{
			"NONE", "COMBAT", "WEAPON_DRAWN", "SPRINTING", "AIRBORNE",
			"SWIMMING", "MENU", "LOADING", "DIALOGUE", "FURNITURE",
			"SCRIPTED_SCENE", "EXTERNAL_SCENE", "NO_FITTED_PROFILE"
		};
		constexpr std::array kPhaseNames{
			"UNSEALED", "SEALING", "SEALED", "UNSEALING", "RECONCILING"
		};
		constexpr std::array kRequestReasonNames{
			"UNSAFE_ENVIRONMENT", "MANUAL", "COMBAT", "EXTERNAL_POLICY",
			"AUTOMATIC_SAFE_AREA", "COSMETIC", "ANTICIPATED_EXPOSURE"
		};
		constexpr std::array kStyleNames{
			"FULL", "QUICK", "INSTANT", "ADAPTIVE"
		};
		constexpr std::array kInterruptReasonNames{
			"MOVEMENT", "HIT", "COMBAT", "WEAPON_DRAWN", "CELL_CHANGED",
			"EQUIPMENT_CHANGED", "LOADING", "EXTERNAL_SCENE", "MENU",
			"DIALOGUE", "FURNITURE"
		};

		// SFSE supplies a beat, never an engine execution context. Animation owns
		// the verified frame drain and cancels queued work on world replacement.
		class FrameTickTask final : public SFSE::ITaskDelegate
		{
		public:
			explicit FrameTickTask(const OSF::API::OSFEngineAPI* engine) : _engine(engine) {}
			void Run() override
			{
				if (_pending.exchange(true, std::memory_order_acq_rel)) return;
				if (!_engine->Post([](void* context, bool execute) {
					auto& self = *static_cast<FrameTickTask*>(context);
					try {
						if (execute) RuntimeService::GetSingleton().Tick();
					} catch (...) {
						REX::ERROR("[Runtime] helmet frame processing failed");
					}
					self._pending.store(false, std::memory_order_release);
				}, this)) _pending.store(false, std::memory_order_release);
			}
			void Destroy() override {} // Permanent task and callback context have process lifetime.
		private:
			const OSF::API::OSFEngineAPI* _engine;
			std::atomic_bool _pending{ false };
		};

	}

	RuntimeService& RuntimeService::GetSingleton()
	{
		// Settings and Animation callbacks retain this process-lifetime service.
		static RuntimeService* const singleton = new RuntimeService();
		return *singleton;
	}

	double RuntimeService::NowSeconds()
	{
		using clock = std::chrono::steady_clock;
		return std::chrono::duration<double>(
			clock::now().time_since_epoch()).count();
	}

	void RuntimeService::SetGameVersionVerified(bool a_verified)
	{
		_gameVersionVerified = a_verified;
	}

	bool RuntimeService::Initialize()
	{
		if (_tickInstalled) return true;
		if (!_gameVersionVerified) {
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
		_engineEventToken = engine->Subscribe([](OSF::API::EngineEvent event, void* context) {
			if (event != OSF::API::EngineEvent::WorldReset) return;
			auto& self = *static_cast<RuntimeService*>(context);
			self._environmentReportsAccepted.store(false, std::memory_order_release);
			self._commandEpoch.fetch_add(1, std::memory_order_acq_rel);
			self._worldResetPending.store(true, std::memory_order_release);
		}, this);
		if (_engineEventToken == 0) {
			REX::ERROR("[Runtime] Animation world-reset subscription failed");
			return false;
		}
		static FrameTickTask frameTickTask{ engine };
		tasks->AddPermanentTask(&frameTickTask);
		_tickInstalled = true;
		REX::INFO("[Runtime] helmet processing scheduled through OSF Animation's frame service");
		return true;
	}

	bool RuntimeService::InitializeOnFrame()
	{
		std::scoped_lock lock{ _protocolLock };
		_settings = LoadSettings(
			std::filesystem::path("Data") / "SFSE" / "Plugins" /
			"SuitProtocol" / "settings.json");
		_runtime = std::make_unique<StarfieldRuntime>(_settings, _gameVersionVerified);
		if (!_runtime->Initialize()) {
			return false;
		}
		_protocol = std::make_unique<Protocol>(*_runtime, _settings.protocol);

		// Reverified on installed 1.16.244: ID 838217 is the source object at
		// RVA 5977888, whose vtable is RVA 4B98800. CommonLib's getter is unmapped.
		static const REL::Relocation<RE::BSTEventSource<RE::TESActorActivatedRefEvent>*>
			activationSource{ REL::ID(838217) };
		if (*reinterpret_cast<const std::uintptr_t*>(activationSource.get()) !=
			REL::Offset(0x4B98800).address()) {
			REX::ERROR("[Runtime] player activation event source mismatch");
			return false;
		}
		activationSource->RegisterSink(
			static_cast<RE::BSTEventSink<RE::TESActorActivatedRefEvent>*>(this));
		REX::INFO("[Runtime] registered verified player load-door activation guard");

		if (auto* source = RE::TESLoadGameEvent::GetEventSource()) {
			source->RegisterSink(
				static_cast<RE::BSTEventSink<RE::TESLoadGameEvent>*>(this));
		}
		if (auto* source = RE::TESEquipEvent::GetEventSource()) {
			source->RegisterSink(
				static_cast<RE::BSTEventSink<RE::TESEquipEvent>*>(this));
			REX::INFO("[Runtime] registered player weapon-equip interruption");
		}

		_initialized = true;
		REX::INFO("[Runtime] Suit Protocol initialized in {} mode",
			_settings.mode == BehaviorMode::kAutomatic ? "Automatic" : "Manual");
		return true;
	}

	void RuntimeService::Enqueue(Command a_command)
	{
		std::scoped_lock lock{ _commandLock };
		_commands.push_back(CommandEnvelope{
			.command = std::move(a_command),
			.epoch = _commandEpoch.load(std::memory_order_acquire)
		});
	}

	void RuntimeService::QueueRequest(Request a_request)
	{
		Enqueue(std::move(a_request));
	}

	void RuntimeService::QueueToggle()
	{
		Enqueue(Action::kToggle);
	}

	void RuntimeService::QueueHelmetHold()
	{
		Enqueue(Action::kHelmetHold);
	}

	void RuntimeService::QueueLinRemovalPreview()
	{
		Enqueue(Action::kLinRemovalPreview);
	}

	void RuntimeService::QueueEnvironment(bool a_unsafe)
	{
		QueueEnvironment(a_unsafe ?
			EnvironmentClass::kExposed : EnvironmentClass::kBreathable);
	}

	void RuntimeService::QueueEnvironment(EnvironmentClass a_environment)
	{
		if (!_environmentReportsAccepted.load(std::memory_order_acquire)) {
			return;
		}
		Enqueue(EnvironmentCommand{
			a_environment,
			_evidence.Generation()
		});
	}



	void RuntimeService::QueueInterrupt(
		InterruptReason a_reason, bool a_forceDesired)
	{
		Enqueue(InterruptCommand{ a_reason, a_forceDesired });
	}

	void RuntimeService::QueueReconcile()
	{
		Enqueue(ReconcileCommand{ ReconcileOrigin::kForced });
	}

	void RuntimeService::QueueLoadReconcile()
	{
		Enqueue(ReconcileCommand{ ReconcileOrigin::kLoad });
	}

	void RuntimeService::QueueProxyStow()
	{
		Enqueue(Action::kProxyStow);
	}

	void RuntimeService::UpdatePlayerActivity(
		RE::PlayerCharacter* a_player, double a_nowSeconds)
	{
		switch (_activity.Update(
			a_player != nullptr, a_player && a_player->combatController)) {
		case PlayerActivityTracker::CombatEdge::kEntered:
			// Combat is a deferral, never a reason to seal: vanilla decides.
			if (_settings.mode == BehaviorMode::kAutomatic) {
				_activity.ArmPostCombatHold();
			}
			break;
		case PlayerActivityTracker::CombatEdge::kExited: {
			const double holdSeconds = _settings.combatUnsealHoldSeconds > 0.0F ?
				static_cast<double>(_settings.combatUnsealHoldSeconds) : 0.0;
			if (_activity.StartPostCombatHold(a_nowSeconds, holdSeconds)) {
				REX::INFO(
					"[Automatic] combat ended; automatic motion waits {:.2f}s",
					holdSeconds);
			}
			break;
		}
		case PlayerActivityTracker::CombatEdge::kNone:
			break;
		}
	}

	void RuntimeService::QueueProxyClear()
	{
		Enqueue(Action::kProxyClear);
	}

	void RuntimeService::QueueHelmetDiagnostics()
	{
		Enqueue(Action::kHelmetDiagnostics);
	}

	void RuntimeService::QueueProtocolDiagnostics()
	{
		Enqueue(Action::kProtocolDiagnostics);
	}

	void RuntimeService::QueuePerfDiagnostics()
	{
		Enqueue(Action::kPerfDiagnostics);
	}

	void RuntimeService::QueueApplySettings(LiveSettings a_settings)
	{
		std::scoped_lock lock{ _commandLock };
		const auto epoch = _commandEpoch.load(std::memory_order_acquire);
		for (auto& envelope : _commands) {
			if (auto* existing = std::get_if<ApplySettingsCommand>(&envelope.command)) {
				existing->settings = std::move(a_settings);
				envelope.epoch = epoch;
				return;
			}
		}
		_commands.push_back(CommandEnvelope{
			ApplySettingsCommand{ std::move(a_settings) }, epoch });
	}

	Status RuntimeService::GetStatus() const
	{
		std::scoped_lock lock{ _protocolLock };
		return _protocol ? _protocol->GetStatus() : Status{};
	}

	void RuntimeService::LogProtocolDiagnostics()
	{
		const auto status = _protocol->GetStatus();
		const bool loading = _runtime->IsLoading();
		InterruptReason blocker = InterruptReason::kLoading;
		const auto ownedSceneHandle = status.sceneHandle != 0 ?
			status.sceneHandle : status.helmetHoldSceneHandle;
		const bool available = _runtime->PlayerAvailableForTransition(
			ownedSceneHandle, blocker);
		const bool animationAvailable = _runtime->AnimationAvailable();
		if (!available && blocker == InterruptReason::kMenu) {
			_protocolDiagnosticsFollowup = true;
		}

		const char* overrideName = status.manualOverride ?
			EnumName(*status.manualOverride, kTargetNames) : "NONE";

		REX::INFO(
			"[ProtocolDump] state phase={} stable={} desired={} visual={} "
			"environment={} source={} mode={} override={} active={} "
			"helmetHold={} holdHandle={}",
			EnumName(status.phase, kPhaseNames),
			EnumName(status.stable, kTargetNames),
			EnumName(status.desired, kTargetNames),
			_runtime->VisualSealed() ? "SEALED" : "UNSEALED",
			EnumName(_environmentClass, kEnvironmentNames),
			EnumName(_environmentSource, kEnvironmentSourceNames),
			EnumName(_settings.mode, kModeNames),
			overrideName,
			status.active.has_value(),
			status.holdingHelmet,
			status.helmetHoldSceneHandle);

		if (status.active) {
			const auto& request = *status.active;
			REX::INFO(
				"[ProtocolDump] active target={} reason={} priority={} style={} "
				"handle={} committed={}",
				EnumName(request.target, kTargetNames),
				EnumName(request.reason, kRequestReasonNames),
				static_cast<unsigned>(request.priority),
				EnumName(request.style, kStyleNames),
				status.sceneHandle,
				status.committed);
		} else {
			REX::INFO("[ProtocolDump] active=NONE");
		}

		if (status.pending) {
			const auto& request = *status.pending;
			REX::INFO(
				"[ProtocolDump] pending target={} reason={} priority={} style={}",
				EnumName(request.target, kTargetNames),
				EnumName(request.reason, kRequestReasonNames),
				static_cast<unsigned>(request.priority),
				EnumName(request.style, kStyleNames));
		} else {
			REX::INFO("[ProtocolDump] pending=NONE");
		}

		const auto deferral = ReadAutomaticDeferral(
			available, blocker, NowSeconds());
		const auto intent = _vanilla.Intent();
		REX::INFO(
			"[ProtocolDump] availability={} blocker={} loading={} animation={} "
			"rejectUnsafeUnseal={} safeDwell={:.2f}s cooldown={:.2f}s "
			"combat={} combatHoldUntil={:.3f} adoptionCheck={}",
			available ? "AVAILABLE" : "BLOCKED",
			available ? "NONE" : EnumName(blocker, kInterruptReasonNames),
			loading,
			animationAvailable,
			_settings.protocol.rejectUnsafeUnseal,
			_settings.protocol.safeDwellSeconds,
			_settings.protocol.transitionCooldownSeconds,
			_activity.InCombat(),
			_activity.HoldUntil(),
			_confirmEnvironmentFromAdoption);
		REX::INFO(
			"[ProtocolDump] automatic vanillaIntent={} deferral={} "
			"timeout={:.2f}s fallbacks={} fitted={} speed={:.2f}m/s "
			"vertical={:.2f}m/s",
			intent ? EnumName(*intent, kTargetNames) : "UNKNOWN",
			EnumName(deferral, kDeferralNames),
			_settings.protocol.deferralTimeoutSeconds,
			status.automaticFallbacks,
			_runtime->EquippedHelmetFitted(),
			_motion.HorizontalSpeed(),
			_motion.VerticalSpeed());

		if (_evidence.HaveProbe()) {
			_runtime->LogEnvironmentDiagnostics(_evidence.Probe());
		} else {
			REX::INFO("[EnvironmentProbe] no sample available");
		}
	}

	// Every reason automatic motion should wait, in DESIGN.md order. An
	// unfitted helmet comes first: waiting cannot fix it, so the protocol
	// yields to the instant swap at once.
	DeferralReason RuntimeService::ReadAutomaticDeferral(
		bool a_available, InterruptReason a_unavailableReason,
		double a_nowSeconds)
	{
		if (_doorTransit.Waiting(_evidence.Identity().cellFormID, a_nowSeconds)) {
			return DeferralReason::kLoading;
		}
		if (!a_available && a_unavailableReason == InterruptReason::kLoading) {
			return DeferralReason::kLoading;
		}
		if (!_runtime->EquippedHelmetFitted()) {
			return DeferralReason::kNoFittedProfile;
		}
		if (!a_available) {
			return DeferralFromInterrupt(a_unavailableReason);
		}
		if (_activity.AutomaticUnsealHeld(a_nowSeconds)) {
			return DeferralReason::kCombat;
		}
		if (const auto motion = _motion.Deferral(a_nowSeconds);
			motion != DeferralReason::kNone) {
			return motion;
		}
		return _runtime->ReadBodyDeferral();
	}

	void RuntimeService::ForgetVanillaDecision()
	{
		_vanilla.Forget();
		_motion.Reset();
		_doorTransit.Reset();
	}

	// Automatic mode's trigger: vanilla's preference plus environment rules, performed as
	// motion. Also supplies the weakest breathable evidence, as before.
	void RuntimeService::ObserveVanillaPresentation(const Status& a_status)
	{
		if (a_status.active) return; // Scene cues own visibility during motion.
		const auto policy = _runtime->VanillaSealed();
		if (!policy) return;
		const TargetState observed = *policy ?
			TargetState::kSealed : TargetState::kUnsealed;
		if (observed == a_status.stable &&
			_confirmEnvironmentFromAdoption) {
			_confirmEnvironmentFromAdoption = false;
			if (!IsSealed(observed)) {
				_evidence.SetVanillaBreathableEvidence(true);
				ReclassifyEnvironment();
				REX::INFO(
					"[Policy] reconciled vanilla hide state supplied "
					"breathable evidence");
			}
		}

		const auto edge = _vanilla.Observe(
			*_protocol, *_runtime, _settings.automaticStyle, observed);
		if (edge == VanillaEdge::kNone) {
			return;
		}
		_confirmEnvironmentFromAdoption = false;
		_evidence.SetVanillaBreathableEvidence(!IsSealed(observed));
		ReclassifyEnvironment();
		// Vanilla may rewrite its decision every frame; report that once.
		if (edge == VanillaEdge::kDecision || !_vanillaReassertLogged) {
			REX::INFO("[Policy] vanilla {} {}; performing it as automatic motion",
				edge == VanillaEdge::kDecision ? "decided" : "reasserted",
				EnumName(observed, kTargetNames));
		}
		_vanillaReassertLogged = edge == VanillaEdge::kReasserted;
	}

	void RuntimeService::ApplyEnvironmentClassification(
		const EnvironmentClassification& a_classification)
	{
		const auto previousEnvironment = _environmentClass;
		const bool environmentChanged =
			previousEnvironment != a_classification.environment;
		const bool sourceChanged = _environmentSource != a_classification.source;
		if (!environmentChanged && !sourceChanged) {
			return;
		}

		_environmentClass = a_classification.environment;
		_environmentSource = a_classification.source;
		_protocol->SetEnvironment(_environmentClass);
		REX::INFO(
			"[Environment] classification -> {} source={}",
			EnumName(_environmentClass, kEnvironmentNames),
			EnumName(_environmentSource, kEnvironmentSourceNames));

		if (environmentChanged && IsExposed(_environmentClass)) {
			// Manual mode keeps the instant safety seal. Automatic mirrors the
			// vanilla rule as an ordinary automatic request instead, so the
			// equip still plays on the exposed side, defers, or falls back to
			// the instant swap. It backstops a vanilla show that the committed
			// write-back masked, and merges with the observed decision.
			const bool automatic = _settings.mode == BehaviorMode::kAutomatic;
			_protocol->Submit(Request{
				.target = TargetState::kSealed,
				.reason = RequestReason::kUnsafeEnvironment,
				.priority = automatic ? Priority::kHigh : Priority::kCritical,
				.style = automatic ? _settings.automaticStyle : AnimationStyle::kFull
			});
		}
	}

	void RuntimeService::ReclassifyEnvironment()
	{
		ApplyEnvironmentClassification(_evidence.Classify());
	}

	void RuntimeService::UpdateEnvironmentProbe(
		const EnvironmentProbe& a_probe, bool a_identityChanged)
	{
		if (a_identityChanged &&
			_evidence.Identity() != EnvironmentIdentity{}) {
			const auto& previous = _evidence.Identity();
			REX::INFO(
				"[Environment] identity changed cell {:08X}->{:08X} "
				"location {:08X}->{:08X} ship {:08X}->{:08X}; "
				"invalidating prior evidence",
				previous.cellFormID,
				a_probe.identity.cellFormID,
				previous.locationFormID,
				a_probe.identity.locationFormID,
				previous.shipFormID,
				a_probe.identity.shipFormID);
		}

		if (a_identityChanged) {
			// Vanilla re-decides on area changes, possibly with the value the
			// committed write-back already holds; that write is invisible.
			_vanilla.Forget();
		}
		_evidence.UpdateProbe(a_probe, a_identityChanged);
		ReclassifyEnvironment();
	}

	void RuntimeService::ResetEnvironmentEvidence()
	{
		_evidence.Reset();
		_environmentProbeCountdown = 0;
		ApplyEnvironmentClassification({});
	}

	void RuntimeService::DrainCommands(bool a_acceptEnvironmentReports,
		bool a_acceptGameplayCommands, std::uint64_t a_epoch)
	{
		std::vector<CommandEnvelope> commands;
		{
			std::scoped_lock lock{ _commandLock };
			commands.swap(_commands);
		}

		if (!commands.empty()) {
			REX::INFO("[Command] processing {} queued command(s)", commands.size());
		}

		for (auto& envelope : commands) {
			const bool stale = envelope.epoch != a_epoch;
			std::visit([this, a_acceptEnvironmentReports,
				a_acceptGameplayCommands, stale](auto& value) {
				using T = std::decay_t<decltype(value)>;
				if constexpr (std::is_same_v<T, Request>) {
					if (stale || !a_acceptGameplayCommands) {
						REX::INFO("[Command] discarded stale or lifecycle-blocked request");
						return;
					}
					_protocol->Submit(value);
				} else if constexpr (std::is_same_v<T, EnvironmentCommand>) {
					if (!a_acceptEnvironmentReports) {
						REX::INFO(
							"[Command] discarded explicit environment during loading");
						return;
					}
					if (!_evidence.ApplyExplicitReport(
							value.environment, value.generation)) {
						REX::INFO(
							"[Command] discarded stale explicit environment generation {} (current {})",
							value.generation, _evidence.Generation());
						return;
					}
					if (value.environment == EnvironmentClass::kUnknown) {
						REX::INFO(
							"[Command] explicit environment released to classifier");
					} else {
						REX::INFO("[Command] explicit environment -> {}",
							EnumName(value.environment, kEnvironmentNames));
					}
					ReclassifyEnvironment();
				} else if constexpr (std::is_same_v<T, InterruptCommand>) {
					if (stale || !a_acceptGameplayCommands) {
						REX::INFO("[Command] discarded stale or lifecycle-blocked interrupt");
						return;
					}
					_protocol->Interrupt(value.reason, value.forceDesired);
				} else if constexpr (std::is_same_v<T, EquipmentCommand>) {
					if (stale || !a_acceptGameplayCommands) return;
					HandleEquipmentChange(value);
				} else if constexpr (std::is_same_v<T, ActivationCommand>) {
					if (stale || !a_acceptGameplayCommands) return;
					HandleActivation(value);
				} else if constexpr (std::is_same_v<T, ApplySettingsCommand>) {
					const auto modeWas = _settings.mode;
					static_cast<LiveSettings&>(_settings) = value.settings;
					_protocol->SetConfig(value.settings.protocol);
					_runtime->ApplySettings(value.settings);

					if (modeWas != _settings.mode) {
						REX::INFO("[Command] mode -> {}",
							EnumName(_settings.mode, kModeNames));
						// Entering Automatic adopts whatever vanilla shows now.
						ForgetVanillaDecision();
						if (_settings.mode != BehaviorMode::kAutomatic) {
							_activity.CancelPostCombatHold();
						}
					}
				} else if constexpr (std::is_same_v<T, ReconcileCommand>) {
					if (value.origin != ReconcileOrigin::kLoad &&
						(stale || !a_acceptGameplayCommands)) {
						REX::INFO("[Command] discarded stale or lifecycle-blocked reconciliation");
						return;
					}
					if (!a_acceptGameplayCommands) {
						_needsReconcile = true;
						return;
					}
					ExecuteReconciliation(value.origin);
				} else if constexpr (std::is_same_v<T, Action>) {
					const bool diagnostic = value == Action::kHelmetDiagnostics ||
						value == Action::kProtocolDiagnostics ||
						value == Action::kPerfDiagnostics;
					if (!diagnostic && (stale || !a_acceptGameplayCommands)) {
						REX::INFO("[Command] discarded stale or lifecycle-blocked action");
						return;
					}
					Execute(value);
				} else {
					static_assert(sizeof(T) == 0, "unhandled command");
				}
			}, envelope.command);
		}
	}

	void RuntimeService::ExecuteReconciliation(
		ReconcileOrigin a_origin)
	{
		_runtime->InvalidateEquippedHelmet();
		REX::INFO("[Command] {}", a_origin == ReconcileOrigin::kLoad ?
			"LoadReconciliation" : "ForceReconciliation");
		_protocol->Reconcile();
		ResetEnvironmentEvidence();
		ForgetVanillaDecision();
		_activity.Reset();
		// Reconciliation adopts the observed visual state, so a vanilla
		// breathable-hide that was already in effect never produces the
		// observed != stable edge below. Confirm it on the next stable tick.
		_confirmEnvironmentFromAdoption = true;
	}

	void RuntimeService::Execute(Action a_action)
	{
		switch (a_action) {
		case Action::kToggle: {
			if (!_runtime->HasEquippedHelmet()) {
				_runtime->Notify("EQUIP A HELMET FIRST");
				break;
			}
			const auto status = _protocol->GetStatus();
			const auto target = IsSealed(status.desired) ?
				TargetState::kUnsealed : TargetState::kSealed;
			REX::INFO("[Command] ToggleManual -> {}",
				IsSealed(target) ? "SEALED" : "UNSEALED");
			_protocol->Submit(Request{
				.target = target,
				.reason = RequestReason::kManual,
				.priority = Priority::kHigh,
				.style = _settings.manualStyle
			});
			break;
		}
		case Action::kHelmetHold: {
			REX::INFO("[Command] ToggleHelmetHold");
			const auto status = _protocol->GetStatus();
			if (status.helmetHoldSceneHandle == 0) {
				InterruptReason reason = InterruptReason::kLoading;
				if (!_runtime->PlayerAvailableForTransition(
						0, reason)) {
					REX::INFO("[Command] helmet hold rejected: {}",
						EnumName(reason, kInterruptReasonNames));
					_runtime->Notify("HANDS BUSY");
					break;
				}
			}
			(void) _protocol->ToggleHelmetHold();
			break;
		}
		case Action::kLinRemovalPreview: {
			const auto status = _protocol->GetStatus();
			if (status.phase != Phase::kSealed || status.active || status.pending ||
				status.helmetHoldSceneHandle != 0 || !_runtime->VisualSealed()) {
				_runtime->Notify("SEAL HELMET BEFORE REMOVAL PREVIEW");
				break;
			}
			if (_runtime->EquippedHelmetForm() != 0x001E2B17) {
				_runtime->Notify("EQUIP CONSTELLATION HELMET FOR THIS PREVIEW");
				break;
			}
			REX::INFO("[Command] Lin removal preview through protocol lifecycle");
			_protocol->Submit(Request{
				.target = TargetState::kUnsealed,
				.reason = RequestReason::kManual,
				.priority = Priority::kHigh,
				.style = AnimationStyle::kFull,
				.sceneOverride = "suitprotocol.preview.lin_removal"
			});
			break;
		}
		case Action::kProxyStow:
			REX::INFO("[Command] DebugStowProxy");
			_runtime->SetStowedHelmetVisible(true);
			break;
		case Action::kProxyClear:
			REX::INFO("[Command] DebugClearProxies");
			// The debug command means "really release everything", not the
			// production hide, which stashes the clone for reuse.
			_runtime->SetStowedHelmetVisible(false);
			_runtime->DestroyProxy();
			break;
		case Action::kHelmetDiagnostics:
			_runtime->LogHelmetDiagnostics();
			break;
		case Action::kProtocolDiagnostics:
			LogProtocolDiagnostics();
			break;
		case Action::kPerfDiagnostics:
			LogPerfDiagnostics();
			break;
		}
	}

	void RuntimeService::LogPerfDiagnostics()
	{
		auto& profiler = GetFrameProfiler();
		for (const auto& line : profiler.SummaryLines()) {
			REX::INFO("[Perf] {}", line);
		}
		_perfResetPending = true;
	}

	void RuntimeService::Tick()
	{
		const auto* main = RE::Main::GetSingleton();
		if (!main || main->quitGame || main->resetGame) return;
		if (!_initialized && !InitializeOnFrame()) return;
		if (_runtime->EngineMutationBlocked()) {
			_environmentReportsAccepted.store(false, std::memory_order_release);
			return;
		}

		auto& profiler = GetFrameProfiler();
		profiler.BeginFrame();
		const double nowSeconds = NowSeconds();

		const bool animationReady = _runtime->AnimationAvailable();
		if (animationReady && _osfSceneEventToken == 0) {
			(void) RegisterOSFNativeEvents();
		}
		const bool animationAvailable = animationReady && _osfSceneEventToken != 0;
		bool loading{ false };
		EnvironmentIdentity environmentIdentity;
		std::optional<EnvironmentProbe> environmentProbe;
		bool environmentIdentityChanged{ false };
		{
			FrameProfiler::Scope scope{ profiler, PerfZone::kEnvironmentProbe };
			loading = _runtime->IsLoading();
			if (!loading) {
				_runtime->RefreshHelmetPresentation();
				environmentIdentity = _runtime->ReadEnvironmentIdentity();
				environmentIdentityChanged = environmentIdentity != _evidence.Identity();
				if (environmentIdentityChanged || _environmentProbeCountdown == 0) {
					environmentProbe = _runtime->ProbeEnvironment();
					environmentIdentityChanged =
						environmentProbe->identity != _evidence.Identity();
					_environmentProbeCountdown = environmentProbe->vanillaHideValue < 0.5F ?
						kSealedEnvironmentProbePollFrames :
						kUnsealedEnvironmentProbePollFrames;
				} else {
					--_environmentProbeCountdown;
				}
			}
		}
		_environmentReportsAccepted.store(!loading, std::memory_order_release);
		if (loading || loading != _wasLoading) {
			_runtime->InvalidateEquippedHelmet();
		}
		if (loading != _wasLoading) {
			_wasLoading = loading;
			const auto epoch = _commandEpoch.fetch_add(
				1, std::memory_order_acq_rel) + 1;
			REX::INFO("[Command] lifecycle epoch {} on {} loading",
				epoch, loading ? "entering" : "leaving");
		}
		const auto commandEpoch = _commandEpoch.load(std::memory_order_acquire);

		std::scoped_lock lock{ _protocolLock };
		if (_worldResetPending.exchange(false, std::memory_order_acq_rel)) {
			_runtime->InvalidateEquippedHelmet();
			_protocol->ResetForLoad();
			_runtime->ResetHairVisibilityForLoad();
			_runtime->DestroyProxy();
			ResetEnvironmentEvidence();
			ForgetVanillaDecision();
			_needsReconcile = true;
		}
		if (_needsReconcile && !loading) {
			ExecuteReconciliation(ReconcileOrigin::kLoad);
			_needsReconcile = false;
		}
		if (loading) {
			// Advance the report generation on every loading frame, even when
			// no cached evidence exists, so delayed pre-load enqueues go stale.
			ResetEnvironmentEvidence();
		} else if (environmentProbe) {
			UpdateEnvironmentProbe(
				*environmentProbe, environmentIdentityChanged);
		}
		{
			FrameProfiler::Scope scope{ profiler, PerfZone::kDrainCommands };
			DrainCommands(!loading, !loading, commandEpoch);
		}
		{
			FrameProfiler::Scope scope{ profiler, PerfZone::kProxyMaintenance };
			_runtime->TickProxyMaintenance(loading);
		}
		auto* player = RE::PlayerCharacter::GetSingleton();
		if (loading) {
			_activity.Reset();
			ForgetVanillaDecision();
		} else {
			UpdatePlayerActivity(player, nowSeconds);
			if (player && _settings.mode == BehaviorMode::kAutomatic) {
				const auto& location = player->data.location;
				_motion.Observe(nowSeconds,
					{ location.x, location.y, location.z },
					player->parentCell ? player->parentCell->formID : 0);
			}
		}

		auto status = _protocol->GetStatus();
		InterruptReason unavailableReason = InterruptReason::kLoading;
		const auto ownedSceneHandle = status.sceneHandle != 0 ?
			status.sceneHandle : status.helmetHoldSceneHandle;
		bool stable{};
		{
			FrameProfiler::Scope scope{ profiler, PerfZone::kAvailabilityCheck };
			stable = _runtime->PlayerAvailableForTransition(
				ownedSceneHandle, unavailableReason);
		}
		if ((status.active || status.helmetHoldSceneHandle != 0) && !stable) {
			_protocol->Interrupt(unavailableReason, false);
			status = _protocol->GetStatus();
		}

		if (_protocolDiagnosticsFollowup &&
			(stable || unavailableReason != InterruptReason::kMenu)) {
			_protocolDiagnosticsFollowup = false;
			REX::INFO("[ProtocolDump] follow-up after diagnostic menu closed");
			LogProtocolDiagnostics();
		}

		// Automatic mode is presentation-layer interception: observe vanilla's
		// decision, hold the committed state, then perform it as motion.
		{
			FrameProfiler::Scope scope{ profiler, PerfZone::kPolicyObservation };
			if (_settings.mode == BehaviorMode::kAutomatic && !loading) {
				ObserveVanillaPresentation(status);
				status = _protocol->GetStatus();
			}
		}

		// Deferral only matters while automatic motion is waiting to start.
		if (!loading) _runtime->MaintainHelmetPresentation();
		if (!status.pending || !IsAutomaticRequest(*status.pending) ||
			status.pending->target != TargetState::kUnsealed) {
			_doorTransit.Reset();
		}
		DeferralReason deferral = DeferralReason::kNone;
		if (!loading && status.pending && !status.active &&
			IsAutomaticRequest(*status.pending)) {
			deferral = ReadAutomaticDeferral(stable, unavailableReason, nowSeconds);
		}
		if (deferral != _loggedDeferral) {
			if (deferral != DeferralReason::kNone) {
				REX::INFO("[Automatic] motion waiting for a clean moment: {}",
					EnumName(deferral, kDeferralNames));
			} else if (status.pending) {
				REX::INFO("[Automatic] clean moment after {}",
					EnumName(_loggedDeferral, kDeferralNames));
			}
			_loggedDeferral = deferral;
		}

		{
			FrameProfiler::Scope scope{ profiler, PerfZone::kProtocolTick };
			_protocol->Tick(Context{
				.nowSeconds = nowSeconds,
				.environment = _environmentClass,
				.playerStable = stable,
				.inCombat = _activity.InCombat(),
				.automaticUnsealHeld = _activity.AutomaticUnsealHeld(nowSeconds),
				.animationAvailable = animationAvailable,
				.loading = loading,
				.deferral = deferral
			});
		}
		if (const auto fallbacks = _protocol->GetStatus().automaticFallbacks;
			fallbacks != _loggedFallbacks) {
			REX::INFO(
				"[Automatic] used the vanilla instant swap (deferral={}, total={})",
				EnumName(deferral, kDeferralNames), fallbacks);
			_loggedFallbacks = fallbacks;
		}

		{
			FrameProfiler::Scope scope{ profiler, PerfZone::kHairMaintenance };
			_runtime->TickHairVisibility(loading);
		}
		const double frameMs = profiler.EndFrame();
		if (frameMs >= profiler.SpikeThresholdMs()) {
			REX::INFO("[Perf] slow frame: {}", profiler.FormatLastFrame());
		}
		if (_perfResetPending) {
			profiler.Reset();
			_perfResetPending = false;
			REX::INFO("[Perf] counters reset at frame boundary");
		}
	}

	bool RuntimeService::RegisterOSFNativeEvents()
	{
		const auto mask = OSF::API::SceneEventType::kCue |
			OSF::API::SceneEventType::kSceneEnd;
		_osfSceneEventToken = _runtime->RegisterSceneEventCallback(
			&RuntimeService::OnOSFSceneEvent, this, 0, mask);
		if (_osfSceneEventToken != 0) {
			REX::INFO(
				"[Runtime] registered synchronous OSF native scene events "
				"(token {:#018x})",
				_osfSceneEventToken);
		}
		return _osfSceneEventToken != 0;
	}

	void RuntimeService::OnOSFSceneEvent(
		const OSF::API::OSFSceneEvent* a_event, void* a_context)
	{
		if (!a_event || a_event->size < sizeof(OSF::API::OSFSceneEvent) ||
			!a_context) {
			return;
		}
		try {
			static_cast<RuntimeService*>(a_context)->HandleOSFSceneEvent(*a_event);
		} catch (...) {
			REX::ERROR("[Runtime] helmet scene callback failed");
		}
	}

	void RuntimeService::HandleOSFSceneEvent(
		const OSF::API::OSFSceneEvent& a_event)
	{
		std::scoped_lock lock{ _protocolLock };
		if (!_protocol || _worldResetPending.load(std::memory_order_acquire) ||
			_needsReconcile || _runtime->EngineMutationBlocked()) {
			return;
		}
		if (a_event.eventType == OSF::API::SceneEventType::kCue) {
			_protocol->OnCue(
				a_event.sceneHandle, a_event.cue ? a_event.cue : "");
		} else if (a_event.eventType ==
			OSF::API::SceneEventType::kSceneEnd) {
			_protocol->OnSceneEnd(a_event.sceneHandle, a_event.result == 0);
		}
	}

	RE::BSEventNotifyControl RuntimeService::ProcessEvent(
		const RE::TESLoadGameEvent&,
		RE::BSTEventSource<RE::TESLoadGameEvent>*)
	{
		QueueLoadReconcile();
		return RE::BSEventNotifyControl::kContinue;
	}

	RE::BSEventNotifyControl RuntimeService::ProcessEvent(
		const RE::TESEquipEvent& a_event,
		RE::BSTEventSource<RE::TESEquipEvent>*)
	{
		auto* player = RE::PlayerCharacter::GetSingleton();
		if (!player || a_event.actor.get() != player) {
			return RE::BSEventNotifyControl::kContinue;
		}
		// Equipment events can arrive on workers. Resolve forms and inspect
		// the player's inventory only when the frame drain consumes this copy.
		Enqueue(EquipmentCommand{ a_event.baseObject, a_event.equipped });
		return RE::BSEventNotifyControl::kContinue;
	}

	RE::BSEventNotifyControl RuntimeService::ProcessEvent(
		const RE::TESActorActivatedRefEvent& a_event,
		RE::BSTEventSource<RE::TESActorActivatedRefEvent>*)
	{
		if (a_event.actor.get() == RE::PlayerCharacter::GetSingleton() && a_event.target) {
			// Resolve the door and inspect its extras only on the frame drain.
			Enqueue(ActivationCommand{ a_event.target->GetFormID() });
		}
		return RE::BSEventNotifyControl::kContinue;
	}

	void RuntimeService::HandleEquipmentChange(const EquipmentCommand& a_command)
	{
		_runtime->InvalidateEquippedHelmet();
		if (a_command.equipped &&
			RE::TESForm::LookupByID<RE::TESObjectWEAP>(a_command.formID)) {
			REX::INFO("[Runtime] player equipped weapon {:08X}; interrupting helmet presentation",
				a_command.formID);
			_protocol->Interrupt(InterruptReason::kEquipmentChanged, false);
			return;
		}

		if (RE::TESForm::LookupByID<RE::TESObjectARMO>(a_command.formID)) {
			const auto equippedHelmet = _runtime->EquippedHelmetForm();
			const bool helmetChanged = a_command.formID == equippedHelmet ||
				(!a_command.equipped && equippedHelmet == 0);
			if (helmetChanged) {
				REX::INFO("[Runtime] player helmet equipment changed {:08X}; reconciling",
					a_command.formID);
				ExecuteReconciliation(ReconcileOrigin::kForced);
			}
		}
	}

	void RuntimeService::HandleActivation(const ActivationCommand& a_command)
	{
		const auto status = _protocol->GetStatus();
		if (_settings.mode != BehaviorMode::kAutomatic || status.active ||
			status.stable != TargetState::kSealed || !status.pending ||
			status.pending->target != TargetState::kUnsealed ||
			!IsAutomaticRequest(*status.pending)) return;

		auto* door = RE::TESForm::LookupByID<RE::TESObjectREFR>(a_command.formID);
		const auto base = door ? door->GetBaseObject() : nullptr;
		const auto* extras = door ? door->extraDataList.get() : nullptr;
		const auto cell = _evidence.Identity().cellFormID;
		if (!base || !base->Is(RE::FormType::kDOOR) || !extras ||
			!extras->HasType(RE::ExtraDataType::kTeleport) || !door->parentCell ||
			door->parentCell->formID != cell) return;
		const auto* lock = extras->GetByType<RE::ExtraLock>();
		if (lock && lock->lock && lock->lock->IsLocked()) return;

		_doorTransit.Begin(cell, NowSeconds());
		REX::INFO("[Automatic] load door {:08X} departing cell {:08X}; holding pending removal",
			a_command.formID, cell);
	}

}
