#include "RuntimeService.h"

#include "RE/B/BSService.h"
#include "RE/M/Main.h"

#include "Util/FrameProfiler.h"

#include <array>

namespace SuitProtocol
{
	namespace
	{
		template <class Fn>
			requires(std::invocable<std::remove_cvref_t<Fn>&>)
		[[nodiscard]] bool TryQueueMainThread(Fn&& a_fn)
		{
			auto* queue = RE::BSService::TaskQueue::GetSingleton();
			if (!queue) {
				return false;
			}

			RE::BSService::QueuedDelegate* task =
				new RE::BSService::detail::QueuedFunctorDelegate<
					std::remove_cvref_t<Fn>>(std::forward<Fn>(a_fn));
			queue->QueueTask(task);
			if (task) {
				delete task;
				return false;
			}
			return true;
		}

		// Address Library ID for RE::Spaceship::RampDownEvent::GetEventSource,
		// proven on Starfield 1.16.244.0. Pinned HERE rather than read from
		// CommonLibSF: upstream ships 0 for this mapping, so taking it from the
		// sibling checkout would make a shipped feature's existence depend on an
		// unpinned dependency — the same source built against clean CommonLibSF
		// would silently lose ramp-down anticipation while the settings menu
		// still offered the toggle.
		//
		// The 174582 annotated beside the upstream constant is legacy metadata,
		// NOT a callable relocation: it resolves to an unrelated two-argument
		// function and crashes dereferencing its missing second argument.
		constexpr std::uint64_t kRampDownEventSourceID{ 120538 };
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
			"SMART", "MANUAL"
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

		// Resolving an ID the running address library does not carry is fatal
		// (REL::IDDB::offset -> REX::FAIL -> TerminateProcess), so this is only
		// ever called behind Initialize()'s verified-build gate.
		[[nodiscard]] RE::BSTEventSource<RE::Spaceship::RampDownEvent>*
			RampDownEventSource()
		{
			using func_t = decltype(&RE::Spaceship::RampDownEvent::GetEventSource);
			static const REL::Relocation<func_t> func{
				REL::ID(kRampDownEventSourceID)
			};
			return func();
		}

		class FrameTickTask final : public SFSE::ITaskDelegate
		{
		public:
			void Run() override
			{
				if (!_firstTickLogged.exchange(true, std::memory_order_acq_rel)) {
					REX::INFO("[Runtime] first SFSE permanent frame task received");
				}

				if (_tickPending.exchange(true, std::memory_order_acq_rel)) {
					return;
				}

				if (!TryQueueMainThread([this]() { RunOnMainThread(); })) {
					_tickPending.store(false, std::memory_order_release);
				}
			}

			void Destroy() override
			{
				// SFSE permanent tasks have process lifetime and are never destroyed.
			}

		private:
			void RunOnMainThread()
			{
				if (!_firstMainTickLogged.exchange(true, std::memory_order_acq_rel)) {
					REX::INFO("[Runtime] first game-thread protocol tick received");
				}
				RuntimeService::GetSingleton().Tick();
				_tickPending.store(false, std::memory_order_release);
			}

			std::atomic_bool _firstTickLogged{ false };
			std::atomic_bool _firstMainTickLogged{ false };
			std::atomic_bool _tickPending{ false };
		};
	}

	RuntimeService& RuntimeService::GetSingleton()
	{
		// UI callbacks are never unsubscribed, so the service needs process lifetime.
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
		if (_initialized) {
			return true;
		}

		const auto* tasks = SFSE::GetTaskInterface();
		if (!tasks || tasks->Version() < SFSE::TaskInterface::kVersion) {
			REX::ERROR(
				"[Runtime] SFSE TaskInterface unavailable; per-frame protocol processing cannot start");
			return false;
		}

		_settings = LoadSettings(
			std::filesystem::path("Data") / "SFSE" / "Plugins" /
			"SuitProtocol" / "settings.json");
		_runtime = std::make_unique<StarfieldRuntime>(_settings, _gameVersionVerified);
		if (!_runtime->Initialize()) {
			return false;
		}
		_protocol = std::make_unique<Protocol>(*_runtime, _settings.protocol);
		_protocol->Reconcile();

		if (auto* source = RE::TESLoadGameEvent::GetEventSource()) {
			source->RegisterSink(
				static_cast<RE::BSTEventSink<RE::TESLoadGameEvent>*>(this));
		}

		if (!_gameVersionVerified) {
			REX::WARN(
				"[Airlock] ramp-down anticipation disabled: address-library ID {} "
				"is only proven on the verified game build",
				kRampDownEventSourceID);
		} else if (auto* source = RampDownEventSource()) {
			source->RegisterSink(
				static_cast<RE::BSTEventSink<RE::Spaceship::RampDownEvent>*>(this));
			REX::INFO("[Airlock] registered player-ship ramp-down anticipation");
		} else {
			REX::WARN("[Airlock] ramp-down event source unavailable");
		}

		static FrameTickTask frameTickTask;
		tasks->AddPermanentTask(&frameTickTask);
		REX::INFO("[Runtime] per-frame tick registered via SFSE TaskInterface v{}",
			tasks->Version());
		_initialized = true;
		REX::INFO("[Runtime] Suit Protocol initialized in {} mode",
			_settings.mode == BehaviorMode::kFollowGame ? "Follow Game" : "Manual");
		return true;
	}

	void RuntimeService::Enqueue(Command a_command)
	{
		std::scoped_lock lock{ _commandLock };
		_commands.push_back(std::move(a_command));
	}

	void RuntimeService::QueueRequest(Request a_request)
	{
		Enqueue(std::move(a_request));
	}

	void RuntimeService::QueueToggle()
	{
		Enqueue(Action::kToggle);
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
			_environmentGeneration.load(std::memory_order_acquire)
		});
	}



	void RuntimeService::QueueRampDown()
	{
		std::scoped_lock lock{ _commandLock };
		for (const auto& command : _commands) {
			if (const auto* action = std::get_if<Action>(&command);
				action && *action == Action::kRampDown) {
				return;
			}
		}
		_commands.emplace_back(Action::kRampDown);
	}


	void RuntimeService::QueueInterrupt(
		InterruptReason a_reason, bool a_forceDesired)
	{
		Enqueue(InterruptCommand{ a_reason, a_forceDesired });
	}

	void RuntimeService::QueueReconcile()
	{
		Enqueue(Action::kReconcile);
	}

	void RuntimeService::QueueProxyHand()
	{
		Enqueue(Action::kProxyHand);
	}

	void RuntimeService::QueueProxyStow()
	{
		Enqueue(Action::kProxyStow);
	}

	void RuntimeService::ObservePlayerShip(RE::PlayerCharacter* a_player)
	{
		if (!a_player) {
			return;
		}

		auto* ship = a_player->GetSpaceship();
		if (!ship) {
			return;
		}

		_rampDownAnticipation.ObservePlayerShip(
			ship->GetFormID(), ship->IsInSpace(true));
	}

	void RuntimeService::ResetPlayerActivity()
	{
		_playerMoving = false;
		_playerInCombat = false;
		_playerWasInCombat = false;
		_tacticalSealActive = false;
		_combatHoldUntil = -1.0;
		_havePlayerPosition = false;
		_lastPlayerPosition = {};
	}

	void RuntimeService::UpdatePlayerActivity(
		RE::PlayerCharacter* a_player, double a_nowSeconds, bool a_resetMovement)
	{
		if (!a_player) {
			ResetPlayerActivity();
			return;
		}

		const auto position = a_player->GetPosition();
		if (_havePlayerPosition && !a_resetMovement) {
			const float dx = position.x - _lastPlayerPosition.x;
			const float dy = position.y - _lastPlayerPosition.y;
			const float dz = position.z - _lastPlayerPosition.z;
			_playerMoving = (dx * dx + dy * dy + dz * dz) > 0.25F;
		} else {
			_playerMoving = false;
		}
		_lastPlayerPosition = position;
		_havePlayerPosition = true;

		_playerInCombat = a_player->combatController != nullptr;
		if (_playerInCombat == _playerWasInCombat) {
			return;
		}

		if (_playerInCombat) {
			_combatHoldUntil = -1.0;
			if (_settings.mode == BehaviorMode::kFollowGame &&
				_settings.tacticalSealInCombat &&
				IsBreathable(_environmentClass)) {
				const auto status = _protocol->GetStatus();
				const bool manualKeepsOpen =
					status.manualOverride == TargetState::kUnsealed;
				if (status.desired == TargetState::kUnsealed && !manualKeepsOpen) {
					REX::INFO(
						"[Tactical] combat entered in breathable environment; "
						"requesting emergency seal");
					_protocol->Submit(Request{
						.target = TargetState::kSealed,
						.reason = RequestReason::kCombat,
						.priority = Priority::kMediumHigh,
						.style = AnimationStyle::kAdaptive
					});
					_tacticalSealActive = true;
				}
			}
		} else if (_tacticalSealActive) {
			const double holdSeconds = _settings.combatUnsealHoldSeconds > 0.0F ?
				static_cast<double>(_settings.combatUnsealHoldSeconds) : 0.0;
			_combatHoldUntil = a_nowSeconds + holdSeconds;
			_tacticalSealActive = false;
			REX::INFO(
				"[Tactical] combat ended; automatic unseal held for {:.2f}s",
				holdSeconds);
			if (_settings.mode == BehaviorMode::kFollowGame &&
				_settings.autoUnsealWhenSafe && IsBreathable(_environmentClass)) {
				SubmitAutomaticSafeUnseal();
			}
		}

		_playerWasInCombat = _playerInCombat;
	}

	void RuntimeService::HandleRampDown()
	{
		auto* player = RE::PlayerCharacter::GetSingleton();
		auto* ship = player ? player->GetSpaceship() : nullptr;
		if (!ship || !_rampDownAnticipation.OnRampDown(
			ship->GetFormID(), ship->IsInSpace(true))) {
			return;
		}

		if (!_settings.rampDownAnticipationEnabled ||
			_settings.mode != BehaviorMode::kFollowGame || IsExposed(_environmentClass)) {
			return;
		}

		const auto status = _protocol->GetStatus();
		if (status.desired == TargetState::kSealed) {
			return;
		}

		REX::INFO(
			"[Airlock] player ship {:08X} ramp lowered; anticipating exposure",
			ship->GetFormID());
		_protocol->ClearManualOverride();
		_protocol->Submit(Request{
			.target = TargetState::kSealed,
			.reason = RequestReason::kAnticipatedExposure,
			.priority = Priority::kMediumHigh,
			.style = AnimationStyle::kQuick
		});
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
		for (auto& command : _commands) {
			if (auto* existing = std::get_if<ApplySettingsCommand>(&command)) {
				existing->settings = std::move(a_settings);
				return;
			}
		}
		_commands.emplace_back(ApplySettingsCommand{ std::move(a_settings) });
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
		const bool available = _runtime->PlayerAvailableForTransition(
			status.sceneHandle, blocker);
		const bool animationAvailable = _runtime->AnimationAvailable();
		if (!available && blocker == InterruptReason::kMenu) {
			_protocolDiagnosticsFollowup = true;
		}

		const char* overrideName = status.manualOverride ?
			EnumName(*status.manualOverride, kTargetNames) : "NONE";

		REX::INFO(
			"[ProtocolDump] state phase={} stable={} desired={} visual={} "
			"environment={} source={} mode={} override={} transitioning={}",
			EnumName(status.phase, kPhaseNames),
			EnumName(status.stable, kTargetNames),
			EnumName(status.desired, kTargetNames),
			_runtime->VisualSealed() ? "SEALED" : "UNSEALED",
			EnumName(_environmentClass, kEnvironmentNames),
			EnumName(_environmentSource, kEnvironmentSourceNames),
			EnumName(_settings.mode, kModeNames),
			overrideName,
			status.transitioning);

		if (status.active) {
			const auto& request = *status.active;
			REX::INFO(
				"[ProtocolDump] active target={} reason={} priority={} style={} "
				"serial={} handle={} committed={}",
				EnumName(request.target, kTargetNames),
				EnumName(request.reason, kRequestReasonNames),
				static_cast<unsigned>(request.priority),
				EnumName(request.style, kStyleNames),
				request.serial,
				status.sceneHandle,
				status.committed);
		} else {
			REX::INFO("[ProtocolDump] active=NONE");
		}

		if (status.pending) {
			const auto& request = *status.pending;
			REX::INFO(
				"[ProtocolDump] pending target={} reason={} priority={} style={} serial={}",
				EnumName(request.target, kTargetNames),
				EnumName(request.reason, kRequestReasonNames),
				static_cast<unsigned>(request.priority),
				EnumName(request.style, kStyleNames),
				request.serial);
		} else {
			REX::INFO("[ProtocolDump] pending=NONE");
		}

		REX::INFO(
			"[ProtocolDump] availability={} blocker={} loading={} animation={} "
			"autoUnseal={} rejectUnsafeUnseal={} safeDwell={:.2f}s "
			"cooldown={:.2f}s rampAnticipation={} tactical={} combat={} "
			"combatHoldUntil={:.3f} suppressObservation={} "
			"adoptionCheck={}",
			available ? "AVAILABLE" : "BLOCKED",
			available ? "NONE" : EnumName(blocker, kInterruptReasonNames),
			loading,
			animationAvailable,
			_settings.autoUnsealWhenSafe,
			_settings.protocol.rejectUnsafeUnseal,
			_settings.protocol.safeDwellSeconds,
			_settings.protocol.transitionCooldownSeconds,
			_settings.rampDownAnticipationEnabled,
			_settings.tacticalSealInCombat,
			_playerInCombat,
			_combatHoldUntil,
			_suppressPolicyObservation,
			_confirmEnvironmentFromAdoption);

		if (_haveEnvironmentProbe) {
			_runtime->LogEnvironmentDiagnostics(_environmentProbe);
		} else {
			REX::INFO("[EnvironmentProbe] no sample available");
		}
	}

	void RuntimeService::SubmitAutomaticSafeUnseal()
	{
		_protocol->Submit(Request{
			.target = TargetState::kUnsealed,
			.reason = RequestReason::kAutomaticSafeArea,
			.priority = Priority::kLow,
			.style = _settings.automaticStyle
		});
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
			_protocol->Submit(Request{
				.target = TargetState::kSealed,
				.reason = RequestReason::kUnsafeEnvironment,
				.priority = Priority::kCritical,
				.style = AnimationStyle::kQuick
			});
		} else if (environmentChanged && IsBreathable(_environmentClass) &&
			_environmentSource != EnvironmentSource::kVanillaPolicy &&
			_settings.autoUnsealWhenSafe) {
			SubmitAutomaticSafeUnseal();
		}
	}

	void RuntimeService::ReclassifyEnvironment()
	{
		EnvironmentEvidence evidence{
			.explicitReport = _explicitEnvironment,
			.notSealedEnvironment =
				_haveEnvironmentProbe && _environmentProbe.NotSealedEnvironment(),
			.exterior =
				_haveEnvironmentProbe && _environmentProbe.cellExterior,
			.breathablePlanetAtmosphere = _haveEnvironmentProbe ?
				_environmentProbe.breathablePlanetAtmosphere : std::nullopt,
			.vanillaBreathablePolicy = _vanillaBreathableEvidence
		};
		ApplyEnvironmentClassification(ClassifyEnvironment(evidence));
	}

	void RuntimeService::UpdateEnvironmentProbe(
		const EnvironmentProbe& a_probe, bool a_identityChanged)
	{
		if (a_identityChanged) {
			if (_environmentIdentity != EnvironmentIdentity{}) {
				REX::INFO(
					"[Environment] identity changed cell {:08X}->{:08X} "
					"location {:08X}->{:08X} ship {:08X}->{:08X}; "
					"invalidating prior evidence",
					_environmentIdentity.cellFormID,
					a_probe.identity.cellFormID,
					_environmentIdentity.locationFormID,
					a_probe.identity.locationFormID,
					_environmentIdentity.shipFormID,
					a_probe.identity.shipFormID);
			}
			_environmentGeneration.fetch_add(1, std::memory_order_acq_rel);
			_explicitEnvironment.reset();
			_vanillaBreathableEvidence = false;
		}

		_environmentIdentity = a_probe.identity;
		_environmentProbe = a_probe;
		_haveEnvironmentProbe = a_probe.playerPresent;
		ReclassifyEnvironment();
	}

	void RuntimeService::ResetEnvironmentEvidence()
	{
		_environmentGeneration.fetch_add(1, std::memory_order_acq_rel);
		_explicitEnvironment.reset();
		_vanillaBreathableEvidence = false;
		_environmentIdentity = {};
		_environmentProbe = {};
		_haveEnvironmentProbe = false;
		_environmentProbeCountdown = 0;
		ApplyEnvironmentClassification({});
	}

	void RuntimeService::DrainCommands(bool a_acceptEnvironmentReports)
	{
		std::vector<Command> commands;
		{
			std::scoped_lock lock{ _commandLock };
			commands.swap(_commands);
		}

		if (!commands.empty()) {
			REX::INFO("[Command] processing {} queued command(s)", commands.size());
		}

		for (auto& command : commands) {
			std::visit([this, a_acceptEnvironmentReports](auto& value) {
				using T = std::decay_t<decltype(value)>;
				if constexpr (std::is_same_v<T, Request>) {
					_protocol->Submit(value);
				} else if constexpr (std::is_same_v<T, EnvironmentCommand>) {
					if (!a_acceptEnvironmentReports) {
						REX::INFO(
							"[Command] discarded explicit environment during loading");
						return;
					}
					const auto currentGeneration =
						_environmentGeneration.load(std::memory_order_acquire);
					if (value.generation != currentGeneration) {
						REX::INFO(
							"[Command] discarded stale explicit environment generation {} (current {})",
							value.generation, currentGeneration);
						return;
					}
					if (value.environment == EnvironmentClass::kUnknown) {
						_explicitEnvironment.reset();
						REX::INFO(
							"[Command] explicit environment released to classifier");
					} else {
						_explicitEnvironment = value.environment;
						REX::INFO("[Command] explicit environment -> {}",
							EnumName(value.environment, kEnvironmentNames));
					}
					ReclassifyEnvironment();
				} else if constexpr (std::is_same_v<T, InterruptCommand>) {
					_protocol->Interrupt(value.reason, value.forceDesired);
				} else if constexpr (std::is_same_v<T, ApplySettingsCommand>) {
					const bool autoUnsealWas = _settings.autoUnsealWhenSafe;
					const bool tacticalWas = _settings.tacticalSealInCombat;
					static_cast<LiveSettings&>(_settings) = value.settings;
					_protocol->SetConfig(value.settings.protocol);
					_runtime->ApplySettings(value.settings);

					if (!autoUnsealWas && _settings.autoUnsealWhenSafe &&
						IsBreathable(_environmentClass)) {
						REX::INFO(
							"[Command] auto-unseal enabled while safe -> "
							"re-evaluating");
						SubmitAutomaticSafeUnseal();
					}
					if (tacticalWas && !_settings.tacticalSealInCombat) {
						_tacticalSealActive = false;
						_combatHoldUntil = -1.0;
						if (_settings.autoUnsealWhenSafe &&
							IsBreathable(_environmentClass)) {
							SubmitAutomaticSafeUnseal();
						}
					}
				} else if constexpr (std::is_same_v<T, Action>) {
					Execute(value);
				} else {
					static_assert(sizeof(T) == 0, "unhandled command");
				}
			}, command);
		}
	}

	void RuntimeService::Execute(Action a_action)
	{
		switch (a_action) {
		case Action::kToggle: {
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
		case Action::kReconcile:
			REX::INFO("[Command] ForceReconciliation");
			_protocol->Reconcile();
			ResetEnvironmentEvidence();
			_rampDownAnticipation.Reset();
			ResetPlayerActivity();
			// Reconciliation adopts the observed visual state, so a vanilla
			// breathable-hide that was already in effect never produces the
			// observed != stable edge below. Confirm it on the next stable tick.
			_confirmEnvironmentFromAdoption = true;
			break;
		case Action::kRampDown:
			HandleRampDown();
			break;
		case Action::kProxyHand:
			REX::INFO("[Command] DebugShowHandProxy");
			_runtime->ShowHandProxy();
			break;
		case Action::kProxyStow:
			REX::INFO("[Command] DebugStowProxy");
			_runtime->SetStowedHelmetVisible(true);
			break;
		case Action::kProxyClear:
			REX::INFO("[Command] DebugClearProxies");
			// The debug command means "really release everything", not the
			// production hide, which stashes the clone for reuse.
			_runtime->SetStowedHelmetVisible(false);
			_runtime->DestroyAllProxies();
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
		if (!_protocol || !_runtime) {
			return;
		}

		auto& profiler = GetFrameProfiler();
		profiler.BeginFrame();
		const double nowSeconds = NowSeconds();

		const bool animationAvailable = _runtime->AnimationAvailable();
		if (animationAvailable && _osfSceneEventToken == 0) {
			(void) RegisterOSFNativeEvents();
		}
		bool loading{ false };
		std::optional<EnvironmentProbe> environmentProbe;
		bool environmentIdentityChanged{ false };
		{
			FrameProfiler::Scope scope{ profiler, PerfZone::kEnvironmentProbe };
			loading = _runtime->IsLoading();
			if (!loading) {
				const auto identity = _runtime->ReadEnvironmentIdentity();
				environmentIdentityChanged = identity != _environmentIdentity;
				if (environmentIdentityChanged || _environmentProbeCountdown == 0) {
					environmentProbe = _runtime->ProbeEnvironment();
					environmentIdentityChanged =
						environmentProbe->identity != _environmentIdentity;
					_environmentProbeCountdown = _runtime->VisualSealed() ?
						kSealedEnvironmentProbePollFrames :
						kUnsealedEnvironmentProbePollFrames;
				} else {
					--_environmentProbeCountdown;
				}
			}
		}
		_environmentReportsAccepted.store(!loading, std::memory_order_release);

		std::scoped_lock lock{ _protocolLock };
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
			DrainCommands(!loading);
		}
		{
			FrameProfiler::Scope scope{ profiler, PerfZone::kProxyMaintenance };
			_runtime->TickProxyMaintenance();
		}

		auto* player = RE::PlayerCharacter::GetSingleton();
		ObservePlayerShip(player);
		if (loading) {
			ResetPlayerActivity();
		} else {
			UpdatePlayerActivity(player, nowSeconds, environmentIdentityChanged);
		}

		auto status = _protocol->GetStatus();
		InterruptReason unavailableReason = InterruptReason::kLoading;
		bool stable{};
		{
			FrameProfiler::Scope scope{ profiler, PerfZone::kAvailabilityCheck };
			stable = _runtime->PlayerAvailableForTransition(
				status.sceneHandle, unavailableReason);
		}
		if (status.transitioning && !stable) {
			_protocol->Interrupt(unavailableReason, false);
			status = _protocol->GetStatus();
		}

		if (_protocolDiagnosticsFollowup &&
			(stable || unavailableReason != InterruptReason::kMenu)) {
			_protocolDiagnosticsFollowup = false;
			REX::INFO("[ProtocolDump] follow-up after diagnostic menu closed");
			LogProtocolDiagnostics();
		}

		// Follow Game is presentation-layer interception: observe a policy change,
		// restore the last committed state, then schedule the visual transition.
		{
			FrameProfiler::Scope scope{ profiler, PerfZone::kPolicyObservation };
			if (_settings.mode == BehaviorMode::kFollowGame &&
				!loading && !status.transitioning && !_suppressPolicyObservation) {
				const TargetState observed = _runtime->VisualSealed() ?
					TargetState::kSealed : TargetState::kUnsealed;
				if (observed == status.stable && _confirmEnvironmentFromAdoption) {
					_confirmEnvironmentFromAdoption = false;
					if (!IsSealed(observed)) {
						_vanillaBreathableEvidence = true;
						ReclassifyEnvironment();
						REX::INFO(
							"[Policy] reconciled vanilla hide state supplied "
							"breathable evidence");
					}
				}
				if (observed != status.stable) {
					_confirmEnvironmentFromAdoption = false;
					_vanillaBreathableEvidence = !IsSealed(observed);
					ReclassifyEnvironment();
					REX::INFO("[Policy] vanilla presentation request {} updated evidence",
						EnumName(observed, kTargetNames));

					_suppressPolicyObservation = true;
					_runtime->SetVisualSealed(IsSealed(status.stable));
					_protocol->Submit(Request{
						.target = observed,
						.reason = RequestReason::kExternalPolicy,
						.priority = Priority::kMedium,
						.style = _settings.automaticStyle
					});
				}
			} else {
				_suppressPolicyObservation = false;
			}
		}

		{
			FrameProfiler::Scope scope{ profiler, PerfZone::kProtocolTick };
			_protocol->Tick(Context{
				.nowSeconds = nowSeconds,
				.environment = _environmentClass,
				.playerStable = stable,
				.playerMoving = _playerMoving,
				.inCombat = _playerInCombat,
				.automaticUnsealHeld =
					_playerInCombat || nowSeconds < _combatHoldUntil,
				.animationAvailable = animationAvailable,
				.loading = loading
			});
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
		static_cast<RuntimeService*>(a_context)->HandleOSFSceneEvent(*a_event);
	}

	void RuntimeService::HandleOSFSceneEvent(
		const OSF::API::OSFSceneEvent& a_event)
	{
		std::scoped_lock lock{ _protocolLock };
		if (!_protocol) {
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
		QueueReconcile();
		return RE::BSEventNotifyControl::kContinue;
	}

	RE::BSEventNotifyControl RuntimeService::ProcessEvent(
		const RE::Spaceship::RampDownEvent&,
		RE::BSTEventSource<RE::Spaceship::RampDownEvent>*)
	{
		QueueRampDown();
		return RE::BSEventNotifyControl::kContinue;
	}
}

