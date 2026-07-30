#include "RuntimeService.h"

#include "RE/B/BSScriptUtil.h"
#include "RE/B/BSService.h"
#include "RE/M/Main.h"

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
		_runtime = std::make_unique<StarfieldRuntime>(_settings);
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
		Enqueue(EnvironmentCommand{ a_environment });
	}


	void RuntimeService::QueueCue(std::int32_t a_handle, std::string a_cue)
	{
		Enqueue(CueCommand{ a_handle, std::move(a_cue) });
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

	void RuntimeService::QueueSceneEnd(std::int32_t a_handle, bool a_success)
	{
		Enqueue(EndCommand{ a_handle, a_success });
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

	void RuntimeService::SubmitAutomaticSafeUnseal()
	{
		_protocol->Submit(Request{
			.target = TargetState::kUnsealed,
			.reason = RequestReason::kAutomaticSafeArea,
			.priority = Priority::kLow,
			.style = _settings.automaticStyle
		});
	}

	void RuntimeService::DrainCommands()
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
			std::visit([this](auto& value) {
				using T = std::decay_t<decltype(value)>;
				if constexpr (std::is_same_v<T, Request>) {
					_protocol->Submit(value);
				} else if constexpr (std::is_same_v<T, EnvironmentCommand>) {
					const bool changed = _environmentUnsafe != value.unsafe;
					_environmentUnsafe = value.unsafe;
					REX::INFO("[Command] environment -> {}",
						value.unsafe ? "UNSAFE" : "SAFE");
					if (value.unsafe) {
						_protocol->Submit(Request{
							.target = TargetState::kSealed,
							.reason = RequestReason::kUnsafeEnvironment,
							.priority = Priority::kCritical,
							.style = AnimationStyle::kQuick
						});
					} else if (changed && _settings.autoUnsealWhenSafe) {
						SubmitAutomaticSafeUnseal();
					}
				} else if constexpr (std::is_same_v<T, CueCommand>) {
					_protocol->OnCue(value.handle, value.cue);
				} else if constexpr (std::is_same_v<T, EndCommand>) {
					_protocol->OnSceneEnd(value.handle, value.success);
				} else if constexpr (std::is_same_v<T, InterruptCommand>) {
					_protocol->Interrupt(value.reason, value.forceDesired);
				} else if constexpr (std::is_same_v<T, ApplySettingsCommand>) {
					const bool autoUnsealWas = _settings.autoUnsealWhenSafe;
					static_cast<LiveSettings&>(_settings) = value.settings;
					_protocol->SetConfig(value.settings.protocol);
					_runtime->ApplySettings(value.settings);

					if (!autoUnsealWas && _settings.autoUnsealWhenSafe &&
						!_environmentUnsafe) {
						REX::INFO(
							"[Command] auto-unseal enabled while safe -> "
							"re-evaluating");
						SubmitAutomaticSafeUnseal();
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
			_rampDownAnticipation.Reset();
			_bridgeInitialized = false;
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
			_runtime->SetStowedHelmetVisible(false);
			break;
		case Action::kHelmetDiagnostics:
			_runtime->LogHelmetDiagnostics();
			break;
		}
	}

	void RuntimeService::Tick()
	{
		if (!_protocol || !_runtime) {
			return;
		}

		const bool animationAvailable = _runtime->AnimationAvailable();
		if (animationAvailable && !_bridgeInitialized) {
			_bridgeInitialized = RegisterOSFBridge();
		}

		std::scoped_lock lock{ _protocolLock };
		DrainCommands();
		_runtime->TickProxyMaintenance();

		auto* player = RE::PlayerCharacter::GetSingleton();
		ObservePlayerShip(player);
		const bool paused = [] {
			auto* main = RE::Main::GetSingleton();
			return main && main->isGameMenuPaused;
		}();
		// CommonLibSF currently leaves Actor::IsJumping bound to REL::ID(0).
		// Restore jump gating only after that predicate has a verified relocation.
		// Actor::IsInCombat()'s virtual slot is unreliable on 1.16.244. OSF's
		// runtime-proven guard reads the combat-controller member directly.
		const bool stable = player && !paused &&
			player->combatController == nullptr;

		// Follow Game is presentation-layer interception: observe a policy change,
		// restore the last committed state, then schedule the visual transition.
		const auto status = _protocol->GetStatus();
		if (_settings.mode == BehaviorMode::kFollowGame &&
			!status.transitioning && !_suppressPolicyObservation) {
			const TargetState observed = _runtime->VisualSealed() ?
				TargetState::kSealed : TargetState::kUnsealed;
			if (observed != status.stable) {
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

		_protocol->Tick(Context{
			.nowSeconds = NowSeconds(),
			.environmentUnsafe = _environmentUnsafe,
			.playerStable = stable,
			.animationAvailable = animationAvailable,
			.loading = false
		});
	}

	bool RuntimeService::RegisterOSFBridge()
	{
		auto* game = RE::GameVM::GetSingleton();
		auto* vm = game ? game->GetVM() : nullptr;
		if (!vm) {
			return false;
		}
		const bool dispatched = vm->DispatchStaticCall(
			"SuitProtocol_OSFBridge", "Initialize",
			[](RE::BSScrapArray<RE::BSScript::Variable>& a_args) {
				a_args.clear();
				return true;
			},
			RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor>(), 0);
		if (!dispatched) {
			REX::WARN("[Runtime] OSF Papyrus bridge initialization dispatch failed");
		}
		return dispatched;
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

