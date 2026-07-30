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
		static RuntimeService singleton;
		return singleton;
	}

	double RuntimeService::NowSeconds()
	{
		using clock = std::chrono::steady_clock;
		return std::chrono::duration<double>(
			clock::now().time_since_epoch()).count();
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

	Status RuntimeService::GetStatus() const
	{
		std::scoped_lock lock{ _protocolLock };
		return _protocol ? _protocol->GetStatus() : Status{};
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
						_protocol->Submit(Request{
							.target = TargetState::kUnsealed,
							.reason = RequestReason::kAutomaticSafeArea,
							.priority = Priority::kLow,
							.style = _settings.automaticStyle
						});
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
					_bridgeInitialized = false;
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
}

