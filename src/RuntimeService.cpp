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
		// Deliberately leaked. The OSF UI settings and hotkey sinks
		// (src/Integration/UISettings.cpp) are never unsubscribed, so OSFUI.dll
		// may still pump a change or a key press after this DLL's atexit
		// handlers would have run. A function-local static with a non-trivial
		// destructor would leave _commandLock/_commands destroyed under those
		// callbacks; a leaked instance has true process lifetime instead.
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

		// A runtime gate, not `if constexpr`: both paths always compile, so the
		// feature can never be silently optimized out of a build by a dependency
		// the repo does not pin. On an unverified game build the ID is not known
		// to map to the right function, and resolving a missing one terminates
		// the process, so the hook stays dormant and says so.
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

	void RuntimeService::QueueRequest(Request a_request)
	{
		std::scoped_lock lock{ _commandLock };
		_commands.emplace_back(a_request);
	}

	void RuntimeService::QueueToggle()
	{
		std::scoped_lock lock{ _commandLock };
		_commands.emplace_back(ToggleCommand{});
	}

	void RuntimeService::QueueEnvironment(bool a_unsafe)
	{
		std::scoped_lock lock{ _commandLock };
		_commands.emplace_back(EnvironmentCommand{ a_unsafe });
	}

	void RuntimeService::QueueCue(std::int32_t a_handle, std::string a_cue)
	{
		std::scoped_lock lock{ _commandLock };
		_commands.emplace_back(CueCommand{ a_handle, std::move(a_cue) });
	}

	void RuntimeService::QueueRampDown()
	{
		std::scoped_lock lock{ _commandLock };
		for (const auto& command : _commands) {
			if (std::holds_alternative<RampDownCommand>(command)) {
				return;
			}
		}
		_commands.emplace_back(RampDownCommand{});
	}

	void RuntimeService::QueueSceneEnd(std::int32_t a_handle, bool a_success)
	{
		std::scoped_lock lock{ _commandLock };
		_commands.emplace_back(EndCommand{ a_handle, a_success });
	}

	void RuntimeService::QueueInterrupt(
		InterruptReason a_reason, bool a_forceDesired)
	{
		std::scoped_lock lock{ _commandLock };
		_commands.emplace_back(InterruptCommand{ a_reason, a_forceDesired });
	}

	void RuntimeService::QueueReconcile()
	{
		std::scoped_lock lock{ _commandLock };
		_commands.emplace_back(ReconcileCommand{});
	}

	void RuntimeService::QueueProxyHand()
	{
		std::scoped_lock lock{ _commandLock };
		_commands.emplace_back(ProxyHandCommand{});
	}

	void RuntimeService::QueueProxyStow()
	{
		std::scoped_lock lock{ _commandLock };
		_commands.emplace_back(ProxyStowCommand{});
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
			_settings.mode != BehaviorMode::kFollowGame || _environmentUnsafe) {
			return;
		}

		const auto status = _protocol->GetStatus();
		if (status.desired == TargetState::kSealed) {
			return;
		}

		REX::INFO(
			"[Airlock] player ship {:08X} ramp lowered; anticipating exposure",
			ship->GetFormID());
		_protocol->Submit(Request{
			.target = TargetState::kSealed,
			.reason = RequestReason::kAnticipatedExposure,
			.priority = Priority::kMediumHigh,
			.style = AnimationStyle::kQuick
		});
	}

	void RuntimeService::QueueProxyClear()
	{
		std::scoped_lock lock{ _commandLock };
		_commands.emplace_back(ProxyClearCommand{});
	}

	void RuntimeService::QueueHelmetDiagnostics()
	{
		std::scoped_lock lock{ _commandLock };
		_commands.emplace_back(HelmetDiagnosticsCommand{});
	}

	// OSF UI's settings sink fires once per KEY, not once per commit, so the
	// subscribe replay delivers every value back to back. Coalescing turns that
	// burst into a single command and bounds the queue at one apply forever -
	// which also matters when Initialize() failed and Tick never drains.
	void RuntimeService::QueueApplySettings(LiveSettings a_settings)
	{
		std::scoped_lock lock{ _commandLock };
		for (auto& command : _commands) {
			if (auto* existing = std::get_if<ApplySettingsCommand>(&command)) {
				existing->settings = a_settings;
				return;
			}
		}
		_commands.emplace_back(ApplySettingsCommand{ a_settings });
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
		std::deque<Command> commands;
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
					if (value.priority == Priority::kVeryLow &&
						value.reason != RequestReason::kCosmetic) {
						value.priority = DefaultPriority(value.reason);
					}
					_protocol->Submit(value);
				} else if constexpr (std::is_same_v<T, ToggleCommand>) {
					const auto status = _protocol->GetStatus();
					Request request;
					request.target = status.desired == TargetState::kSealed ?
						TargetState::kUnsealed : TargetState::kSealed;
					request.reason = RequestReason::kManual;
					request.priority = Priority::kHigh;
					request.style = _settings.manualStyle;
					REX::INFO("[Command] ToggleManual -> {}",
						request.target == TargetState::kSealed ? "SEALED" : "UNSEALED");
					_protocol->Submit(request);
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
				} else if constexpr (std::is_same_v<T, ReconcileCommand>) {
					REX::INFO("[Command] ForceReconciliation");
					_protocol->Reconcile();
					_rampDownAnticipation.Reset();
					_bridgeInitialized = false;
				} else if constexpr (std::is_same_v<T, RampDownCommand>) {
					HandleRampDown();
				} else if constexpr (std::is_same_v<T, ProxyHandCommand>) {
					REX::INFO("[Command] DebugShowHandProxy");
					_runtime->ShowHandProxy();
				} else if constexpr (std::is_same_v<T, ProxyStowCommand>) {
					REX::INFO("[Command] DebugStowProxy");
					_runtime->SetStowedHelmetVisible(true);
				} else if constexpr (std::is_same_v<T, ProxyClearCommand>) {
					REX::INFO("[Command] DebugClearProxies");
					_runtime->SetStowedHelmetVisible(false);
				} else if constexpr (std::is_same_v<T, HelmetDiagnosticsCommand>) {
					_runtime->LogHelmetDiagnostics();
				} else if constexpr (std::is_same_v<T, ApplySettingsCommand>) {
					// Config lives in three copies, all by value. Omit any one
					// and the change silently half-applies.
					const bool autoUnsealWas = _settings.autoUnsealWhenSafe;
					static_cast<LiveSettings&>(_settings) = value.settings;
					_protocol->SetConfig(value.settings.protocol);
					_runtime->ApplySettings(value.settings);

					// autoUnsealWhenSafe is otherwise read only on an

					// environment CHANGE. Turning it on from the settings menu
					// while already in a safe area would do nothing at all
					// until some external mod drove a full unsafe->safe cycle,
					// so re-evaluate it on the off->on edge. Idempotent: the
					// request is Low priority and Protocol drops it once the
					// helmet is already unsealed.
					if (!autoUnsealWas && _settings.autoUnsealWhenSafe &&
						!_environmentUnsafe) {
						REX::INFO(
							"[Command] auto-unseal enabled while safe -> "
							"re-evaluating");
						SubmitAutomaticSafeUnseal();
					}
				} else {
					static_assert(sizeof(T) == 0, "unhandled command alternative");
				}
			}, command);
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

