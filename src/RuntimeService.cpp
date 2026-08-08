#include "RuntimeService.h"

#include "RE/B/BSService.h"
#include "RE/E/ExtraLock.h"
#include "RE/M/Main.h"

#include "Util/FrameProfiler.h"

#include <array>
#include <condition_variable>
#include <cstring>
#include <memory>

namespace SuitProtocol
{
	namespace
	{
		// Starfield 1.16.244's native BSService command stream identifies its
		// owning game-thread context through the drain lock, not a process-lifetime
		// thread ID. The frame loop can migrate between OS threads across frames.
		constexpr std::uint64_t kTaskQueueEnableByteID{ 810305 };
		constexpr std::uint64_t kTaskQueueDrainLockID{ 923104 };

		struct NativeDrainContext
		{
			bool          queueEnabled{};
			std::uint32_t currentThreadID{};
			std::uint32_t ownerThreadID{};

			[[nodiscard]] bool OwnsDrain() const noexcept
			{
				return queueEnabled && ownerThreadID != 0 &&
					currentThreadID == ownerThreadID;
			}
		};

		[[nodiscard]] NativeDrainContext ReadNativeDrainContext() noexcept
		{
			static const REL::Relocation<std::uintptr_t> enableByte{
				REL::ID(kTaskQueueEnableByteID) };
			static const REL::Relocation<std::uintptr_t> drainLock{
				REL::ID(kTaskQueueDrainLockID) };

			NativeDrainContext result;
			std::uint8_t enabled{};
			std::memcpy(&enabled,
				reinterpret_cast<const void*>(enableByte.address()), sizeof(enabled));
			std::memcpy(&result.ownerThreadID,
				reinterpret_cast<const void*>(drainLock.address()),
				sizeof(result.ownerThreadID));
			result.queueEnabled = enabled == 1;
			result.currentThreadID = REX::W32::GetCurrentThreadId();
			return result;
		}

		std::atomic_bool g_nativeDrainProofLogged{ false };
		std::atomic_bool g_nativeDrainRejectionLogged{ false };

		struct StudioOperationCompletion
		{
			std::mutex mutex;
			std::condition_variable ready;
			bool cancelled{};
			bool started{};
			bool done{};
			bool result{};
			std::string error;
		};

		template <class Fn>
			requires(std::invocable<std::remove_cvref_t<Fn>&>)
		[[nodiscard]] bool TryQueueNativeDrain(Fn&& a_fn)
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

		// Address Library ID for RE::TakeoffMenu_ExitShip::GetEventSource, proven
		// on Starfield 1.16.244.0. Pinned here rather than read from
		// CommonLibSF: upstream ships 0 for this mapping, so taking it from the
		// sibling checkout would make a shipped feature's existence depend on an
		// unpinned dependency — the same source built against clean CommonLibSF
		// would silently lose ship-exit anticipation. PE verification linked the
		// function at RVA 0x1678CF0 to the ExitShip event-source vtable.
		constexpr std::uint64_t kTakeoffMenuExitShipEventSourceID{ 93873 };
		// This Address Library entry resolves directly to the 0x28-byte
		// TESActorActivatedRefEvent source object at RVA 0x5977888; its first
		// pointer is the verified 0x4B98800 event-source vtable.
		constexpr std::uint64_t kActorActivatedRefEventSourceID{ 838217 };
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
		[[nodiscard]] RE::BSTEventSource<RE::TakeoffMenu_ExitShip>*
			TakeoffMenuExitShipEventSource()
		{
			using func_t = decltype(&RE::TakeoffMenu_ExitShip::GetEventSource);
			static const REL::Relocation<func_t> func{
				REL::ID(kTakeoffMenuExitShipEventSourceID)
			};
			return func();
		}

		[[nodiscard]] RE::BSTEventSource<RE::TESActorActivatedRefEvent>*
			ActorActivatedRefEventSource()
		{
			static const REL::Relocation<
				RE::BSTEventSource<RE::TESActorActivatedRefEvent>*> source{
				REL::ID(kActorActivatedRefEventSourceID) };
			return source.get();
		}

		[[nodiscard]] bool IsReferenceLocked(const RE::TESObjectREFR* a_reference)
		{
			if (!a_reference) {
				return false;
			}

			// CommonLibSF's TESObjectREFR::IsLocked() routes through GetLock(),
			// whose Address Library ID is intentionally unmapped (0) on the
			// supported 1.16.244 build. Reading ExtraLock uses the guarded extra-data
			// list and REFR_LOCK::IsLocked() is a direct flag test, so neither step
			// performs a relocation lookup.
			const auto* extraData = a_reference->extraDataList.get();
			const auto* extraLock = extraData ?
				extraData->GetByType<RE::ExtraLock>() : nullptr;
			return extraLock && extraLock->lock && extraLock->lock->IsLocked();
		}

		// SFSE permanent tasks rotate across worker threads. This task only
		// coalesces frame notifications and posts the real Tick through the
		// engine's native command stream. Tick independently verifies that its
		// callback owns that stream's drain before touching runtime state.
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

				if (!TryQueueNativeDrain([this]() { RunOnNativeDrain(); })) {
					_tickPending.store(false, std::memory_order_release);
				}
			}

			void Destroy() override
			{
				// SFSE permanent tasks have process lifetime and are never destroyed.
			}

		private:
			void RunOnNativeDrain()
			{
				RuntimeService::GetSingleton().Tick();
				_tickPending.store(false, std::memory_order_release);
			}

			std::atomic_bool _firstTickLogged{ false };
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
		if (auto* source = RE::TESEquipEvent::GetEventSource()) {
			source->RegisterSink(
				static_cast<RE::BSTEventSink<RE::TESEquipEvent>*>(this));
			REX::INFO("[Runtime] registered player weapon-equip interruption");
		}

		if (!_gameVersionVerified) {
			REX::WARN(
				"[ShipBoundary] exit anticipation disabled: address-library IDs {} "
				"and {} are only proven on the verified game build",
				kTakeoffMenuExitShipEventSourceID,
				kActorActivatedRefEventSourceID);
		} else if (auto* source = TakeoffMenuExitShipEventSource()) {
			source->RegisterSink(
				static_cast<RE::BSTEventSink<RE::TakeoffMenu_ExitShip>*>(this));
			REX::INFO("[ShipBoundary] registered cockpit Exit Ship anticipation");
		} else {
			REX::WARN("[ShipBoundary] Exit Ship event source unavailable");
		}

		if (_gameVersionVerified) {
			if (auto* source = ActorActivatedRefEventSource()) {
				source->RegisterSink(static_cast<
					RE::BSTEventSink<RE::TESActorActivatedRefEvent>*>(this));
				REX::INFO("[ShipBoundary] registered player ship-door activation anticipation");
			} else {
				REX::WARN("[ShipBoundary] actor-activation event source unavailable");
			}
		}

		static FrameTickTask frameTickTask;
		tasks->AddPermanentTask(&frameTickTask);
		REX::INFO("[Runtime] per-frame tick producer registered via SFSE TaskInterface v{}",
			tasks->Version());
		_initialized = true;
		REX::INFO("[Runtime] Suit Protocol initialized in {} mode",
			_settings.mode == BehaviorMode::kFollowGame ? "Smart" : "Manual");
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



	void RuntimeService::QueueShipExitIntent()
	{
		std::scoped_lock lock{ _commandLock };
		const auto epoch = _commandEpoch.load(std::memory_order_acquire);
		for (const auto& envelope : _commands) {
			if (envelope.epoch != epoch) continue;
			if (const auto* action = std::get_if<Action>(&envelope.command);
				action && *action == Action::kShipExitIntent) {
				return;
			}
		}
		_commands.push_back(CommandEnvelope{ Action::kShipExitIntent, epoch });
	}


	void RuntimeService::QueueInterrupt(
		InterruptReason a_reason, bool a_forceDesired)
	{
		Enqueue(InterruptCommand{ a_reason, a_forceDesired });
	}

	void RuntimeService::QueueReconcile()
	{
		_shipBoundaryAdoptionPending.store(true, std::memory_order_release);
		Enqueue(ReconcileCommand{ ReconcileOrigin::kForced });
	}

	void RuntimeService::QueueLoadReconcile()
	{
		_shipBoundaryAdoptionPending.store(true, std::memory_order_release);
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
					_activity.ArmTacticalSeal();
				}
			}
			break;
		case PlayerActivityTracker::CombatEdge::kExited: {
			const double holdSeconds = _settings.combatUnsealHoldSeconds > 0.0F ?
				static_cast<double>(_settings.combatUnsealHoldSeconds) : 0.0;
			if (_activity.EndTacticalSeal(a_nowSeconds, holdSeconds)) {
				REX::INFO(
					"[Tactical] combat ended; automatic unseal held for {:.2f}s",
					holdSeconds);
				SubmitAutomaticSafeUnseal();
			}
			break;
		}
		case PlayerActivityTracker::CombatEdge::kNone:
			break;
		}
	}

	void RuntimeService::HandleShipExitIntent()
	{
		if (!_settings.shipExitAnticipationEnabled ||
			_settings.mode != BehaviorMode::kFollowGame) {
			return;
		}

		const auto identity = _runtime->ReadEnvironmentIdentity();
		if (identity.shipFormID == 0) {
			return;
		}

		const auto status = _protocol->GetStatus();
		if (status.desired == TargetState::kSealed) {
			return;
		}

		REX::INFO(
			"[ShipBoundary] ship exit requested aboard {:08X}; requesting anticipatory seal",
			identity.shipFormID);
		_shipExitSealRequested = true;
		_protocol->Submit(Request{
			.target = TargetState::kSealed,
			.reason = RequestReason::kAnticipatedExposure,
			.priority = Priority::kMediumHigh,
			.style = AnimationStyle::kFull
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

	bool RuntimeService::InvokeStudioOperation(
		StudioOperation a_operation, std::string& a_error)
	{
		if (!_gameVersionVerified) {
			a_error =
				"Suit Protocol's native task-drain dispatcher is unavailable on this game version";
			return false;
		}
		if (ReadNativeDrainContext().OwnsDrain()) {
			return a_operation(a_error);
		}

		auto completion = std::make_shared<StudioOperationCompletion>();
		if (!TryQueueNativeDrain([
				operation = std::move(a_operation), completion]() mutable {
				{
					std::scoped_lock lock{ completion->mutex };
					if (completion->cancelled) return;
					completion->started = true;
				}

				std::string error;
				bool result{};
				if (!ReadNativeDrainContext().OwnsDrain()) {
					error = "Suit Protocol rejected a Studio operation outside the native task drain";
				} else {
					try {
						result = operation(error);
					} catch (const std::exception& exception) {
						error = std::string{ "Studio helmet-preview operation failed: " } +
							exception.what();
					} catch (...) {
						error = "Studio helmet-preview operation failed unexpectedly";
					}
				}
				{
					std::scoped_lock lock{ completion->mutex };
					completion->result = result;
					completion->error = std::move(error);
					completion->done = true;
				}
				completion->ready.notify_one();
			})) {
			a_error = "Suit Protocol could not queue the Studio operation on the native task drain";
			return false;
		}

		std::unique_lock lock{ completion->mutex };
		if (!completion->ready.wait_for(lock, std::chrono::seconds{ 2 }, [&]() {
				return completion->done;
			})) {
			if (!completion->started) {
				completion->cancelled = true;
				a_error = "Suit Protocol timed out waiting for the native task drain";
				return false;
			}
			// Once an engine mutation has started, preserve the synchronous API
			// contract instead of reporting failure while it completes later.
			completion->ready.wait(lock, [&]() { return completion->done; });
		}
		a_error = std::move(completion->error);
		return completion->result;
	}

	bool RuntimeService::BeginStudioHelmetPreview(
		const Studio::Setup& a_setup, std::string& a_error)
	{
		ValidatedStudioPreviewSetup setup;
		if (!ValidateStudioPreviewSetup(a_setup, setup, a_error)) {
			return false;
		}
		return InvokeStudioOperation([
			this, setup = std::move(setup)](std::string& error) {
				return BeginStudioHelmetPreviewOnMainThread(setup, error);
			}, a_error);
	}

	bool RuntimeService::BeginStudioHelmetPreviewOnMainThread(
		const ValidatedStudioPreviewSetup& a_setup, std::string& a_error)
	{
		std::scoped_lock lock{ _protocolLock };
		if (!_initialized || !_runtime || !_protocol) {
			a_error = "Suit Protocol is not initialized";
			return false;
		}
		const auto status = _protocol->GetStatus();
		if (status.active || status.pending || status.helmetHoldSceneHandle != 0) {
			a_error = "Suit Protocol is already running a non-Studio helmet transition";
			return false;
		}
		InterruptReason reason = InterruptReason::kLoading;
		if (!_runtime->PlayerAvailableForTransition(0, reason)) {
			a_error = "The player is unavailable for a Studio helmet preview";
			return false;
		}
		if (!_runtime->HasEquippedHelmet()) {
			a_error = "The player has no equipped helmet to preview";
			return false;
		}
		if (IsExposed(_environmentClass)) {
			a_error = "Studio helmet preview is unavailable in confirmed exposure";
			return false;
		}
		if (_studioPreview.active) {
			StopStudioHelmetPreviewOnMainThread();
		}
		_studioPreview = {
			.active = true,
			.visualSealed = _runtime->VisualSealed(),
			.stowedVisible = _runtime->StowedHelmetDesired(),
			.expiresAt = NowSeconds() +
				static_cast<double>(a_setup.leaseMs) / 1000.0,
			.identity = _runtime->ReadEnvironmentIdentity()
		};
		_runtime->SetStudioAttachments(a_setup);
		REX::INFO("[Studio] helmet-preview lease started");
		return true;
	}

	bool RuntimeService::ApplyStudioHelmetState(
		Studio::HelmetState a_state, std::string& a_error)
	{
		if (a_state != Studio::HelmetState::kEquipped &&
			a_state != Studio::HelmetState::kHeld &&
			a_state != Studio::HelmetState::kStowed) {
			a_error = "Studio requested an invalid helmet state";
			return false;
		}
		return InvokeStudioOperation([this, a_state](std::string& error) {
			return ApplyStudioHelmetStateOnMainThread(a_state, error);
		}, a_error);
	}

	bool RuntimeService::ApplyStudioHelmetStateOnMainThread(
		Studio::HelmetState a_state, std::string& a_error)
	{
		std::scoped_lock lock{ _protocolLock };
		if (!_studioPreview.active || !_runtime) {
			a_error = "No Suit Protocol Studio preview lease is active";
			return false;
		}
		if (IsExposed(_environmentClass)) {
			a_error = "Studio helmet preview ended because the environment is exposed";
			StopStudioHelmetPreviewOnMainThread();
			return false;
		}
		switch (a_state) {
		case Studio::HelmetState::kEquipped:
			_runtime->SetStowedHelmetVisible(false);
			_runtime->SetVisualSealed(true);
			break;
		case Studio::HelmetState::kHeld:
			_runtime->SetStowedHelmetVisible(false);
			_runtime->SetVisualSealed(false);
			break;
		case Studio::HelmetState::kStowed:
			_runtime->SetVisualSealed(false);
			_runtime->SetStowedHelmetVisible(true);
			break;
		default:
			a_error = "Studio requested an invalid helmet state";
			return false;
		}
		return true;
	}

	bool RuntimeService::RenewStudioHelmetPreview(
		std::uint32_t a_leaseMs, std::string& a_error)
	{
		if (!ValidateStudioPreviewLease(a_leaseMs, a_error)) {
			return false;
		}
		return InvokeStudioOperation([this, a_leaseMs](std::string& error) {
			return RenewStudioHelmetPreviewOnMainThread(a_leaseMs, error);
		}, a_error);
	}

	bool RuntimeService::RenewStudioHelmetPreviewOnMainThread(
		std::uint32_t a_leaseMs, std::string& a_error)
	{
		std::scoped_lock lock{ _protocolLock };
		if (!_studioPreview.active) {
			a_error = "No Suit Protocol Studio preview lease is active";
			return false;
		}
		_studioPreview.expiresAt = NowSeconds() +
			static_cast<double>(a_leaseMs) / 1000.0;
		return true;
	}

	void RuntimeService::StopStudioHelmetPreview()
	{
		std::string error;
		if (!InvokeStudioOperation([this](std::string&) {
				StopStudioHelmetPreviewOnMainThread();
				return true;
			}, error) && !error.empty()) {
			REX::WARN("[Studio] failed to stop helmet-preview lease: {}", error);
		}
	}

	void RuntimeService::StopStudioHelmetPreviewOnMainThread()
	{
		std::scoped_lock lock{ _protocolLock };
		if (!_studioPreview.active || !_runtime) return;
		const auto snapshot = _studioPreview;
		_studioPreview = {};
		_runtime->ClearStudioAttachments();
		_runtime->SetVisualSealed(snapshot.visualSealed);
		_runtime->SetStowedHelmetVisible(snapshot.stowedVisible);
		REX::INFO("[Studio] helmet-preview lease restored the prior presentation");
	}

	void RuntimeService::LogProtocolDiagnostics()
	{
		const auto status = _protocol->GetStatus();
		const bool loading = _runtime->IsLoading();
		InterruptReason blocker = InterruptReason::kLoading;
		const auto ownedSceneHandle = status.sceneHandle != 0 ?
			status.sceneHandle : status.helmetHoldSceneHandle;
		const bool available = _runtime->PlayerAvailableForTransition(
			ownedSceneHandle, blocker, _osfOverlayOwner != 0);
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

		REX::INFO(
			"[ProtocolDump] availability={} blocker={} loading={} animation={} "
			"autoUnseal={} rejectUnsafeUnseal={} safeDwell={:.2f}s "
			"cooldown={:.2f}s shipExitAnticipation={} tactical={} combat={} "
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
			_settings.shipExitAnticipationEnabled,
			_settings.tacticalSealInCombat,
			_activity.InCombat(),
			_activity.HoldUntil(),
			_suppressPolicyObservation,
			_confirmEnvironmentFromAdoption);

		if (_evidence.HaveProbe()) {
			_runtime->LogEnvironmentDiagnostics(_evidence.Probe());
		} else {
			REX::INFO("[EnvironmentProbe] no sample available");
		}
	}

	// The single precondition for any automatic unseal. Every caller used to
	// repeat these three terms, and a caller that forgot the mode check
	// unsealed a Manual-mode player's helmet on its own.
	bool RuntimeService::AutomaticUnsealAllowed() const
	{
		return _settings.mode == BehaviorMode::kFollowGame &&
		       _settings.autoUnsealWhenSafe &&
		       IsBreathable(_environmentClass);
	}

	void RuntimeService::SubmitAutomaticSafeUnseal()
	{
		if (!AutomaticUnsealAllowed()) {
			return;
		}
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
				.style = AnimationStyle::kFull
			});
		} else if (environmentChanged && !_studioPreview.active &&
			IsBreathable(_environmentClass) &&
			_environmentSource != EnvironmentSource::kVanillaPolicy) {
			SubmitAutomaticSafeUnseal();
		}
	}

	void RuntimeService::ReclassifyEnvironment()
	{
		ApplyEnvironmentClassification(_evidence.Classify());
	}

	void RuntimeService::UpdateEnvironmentProbe(
		const EnvironmentProbe& a_probe, bool a_identityChanged)
	{
		ShipBoundaryTransition shipTransition;
		if (a_probe.playerPresent) {
			if (_shipBoundaryAdoptionPending.exchange(
					false, std::memory_order_acq_rel)) {
				_shipBoundary.Adopt(a_probe.identity.shipFormID);
			} else {
				shipTransition = _shipBoundary.Observe(
					a_probe.identity.shipFormID);
			}
		}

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

		_evidence.UpdateProbe(a_probe, a_identityChanged);
		ReclassifyEnvironment();
		HandleShipBoundary(shipTransition);
	}

	void RuntimeService::HandleShipBoundary(
		const ShipBoundaryTransition& a_transition)
	{
		switch (a_transition.edge) {
		case ShipBoundaryEdge::kNone:
			return;
		case ShipBoundaryEdge::kEntered:
			REX::INFO(
				"[ShipBoundary] entered ship interior {:08X}; waiting for breathable confirmation",
				a_transition.currentShipForm);
			_shipExitSealRequested = false;
			SubmitAutomaticSafeUnseal();
			return;
		case ShipBoundaryEdge::kChanged:
			REX::INFO(
				"[ShipBoundary] ship interior changed {:08X}->{:08X}; re-evaluating safety",
				a_transition.previousShipForm,
				a_transition.currentShipForm);
			_shipExitSealRequested = false;
			SubmitAutomaticSafeUnseal();
			return;
		case ShipBoundaryEdge::kExited:
			REX::INFO(
				"[ShipBoundary] exited ship interior {:08X}; environment={} anticipated={}",
				a_transition.previousShipForm,
				EnumName(_environmentClass, kEnvironmentNames),
				_shipExitSealRequested);
			break;
		}

		_shipExitSealRequested = false;
		if (!_settings.shipExitAnticipationEnabled ||
			_settings.mode != BehaviorMode::kFollowGame ||
			IsExposed(_environmentClass)) {
			return;
		}
		if (IsBreathable(_environmentClass)) {
			SubmitAutomaticSafeUnseal();
			return;
		}

		const auto status = _protocol->GetStatus();
		if (status.desired == TargetState::kSealed) {
			return;
		}
		REX::INFO(
			"[ShipBoundary] exterior safety unknown; requesting conservative seal");
		_protocol->Submit(Request{
			.target = TargetState::kSealed,
			.reason = RequestReason::kAnticipatedExposure,
			.priority = Priority::kMediumHigh,
			.style = AnimationStyle::kFull
		});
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
				} else if constexpr (std::is_same_v<T, ApplySettingsCommand>) {
					const bool autoUnsealWas = _settings.autoUnsealWhenSafe;
					const bool tacticalWas = _settings.tacticalSealInCombat;
					static_cast<LiveSettings&>(_settings) = value.settings;
					_protocol->SetConfig(value.settings.protocol);
					_runtime->ApplySettings(value.settings);

					if (!autoUnsealWas && AutomaticUnsealAllowed()) {
						REX::INFO(
							"[Command] auto-unseal enabled while safe -> "
							"re-evaluating");
						SubmitAutomaticSafeUnseal();
					}
					if (tacticalWas && !_settings.tacticalSealInCombat) {
						_activity.CancelTacticalHold();
						SubmitAutomaticSafeUnseal();
					}
				} else if constexpr (std::is_same_v<T, ReconcileCommand>) {
					if (value.origin != ReconcileOrigin::kLoad &&
						(stale || !a_acceptGameplayCommands)) {
						REX::INFO("[Command] discarded stale or lifecycle-blocked reconciliation");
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
		REX::INFO("[Command] {}", a_origin == ReconcileOrigin::kLoad ?
			"LoadReconciliation" : "ForceReconciliation");
		_protocol->Reconcile();
		ResetEnvironmentEvidence();
		_shipExitSealRequested = false;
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
						0, reason, _osfOverlayOwner != 0)) {
					REX::INFO("[Command] helmet hold rejected: {}",
						EnumName(reason, kInterruptReasonNames));
					_runtime->Notify("HANDS BUSY");
					break;
				}
			}
			(void) _protocol->ToggleHelmetHold();
			break;
		}
		case Action::kShipExitIntent:
			HandleShipExitIntent();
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
		if (!_protocol || !_runtime) {
			return;
		}
		if (!_gameVersionVerified) {
			if (!g_nativeDrainRejectionLogged.exchange(true, std::memory_order_acq_rel)) {
				REX::CRITICAL(
					"[Runtime] refusing protocol Tick: native task-drain ownership is unverified on this game version");
			}
			return;
		}
		const auto drain = ReadNativeDrainContext();
		if (!drain.OwnsDrain()) {
			if (!g_nativeDrainRejectionLogged.exchange(true, std::memory_order_acq_rel)) {
				REX::CRITICAL(
					"[Runtime] refusing protocol Tick outside native task drain "
					"tid={} ownerTid={} enabled={}",
					drain.currentThreadID, drain.ownerThreadID, drain.queueEnabled);
			}
			return;
		}
		if (!g_nativeDrainProofLogged.exchange(true, std::memory_order_acq_rel)) {
			REX::INFO(
				"[Runtime] first verified native-drain protocol tick "
				"tid={} ownerTid={} enabled=true",
				drain.currentThreadID, drain.ownerThreadID);
		}
		if (_runtime->EngineMutationBlocked()) {
			_environmentReportsAccepted.store(false, std::memory_order_release);
			return;
		}

		auto& profiler = GetFrameProfiler();
		profiler.BeginFrame();
		const double nowSeconds = NowSeconds();

		const bool animationAvailable = _runtime->AnimationAvailable();
		if (animationAvailable && _osfOverlayOwner == 0) {
			(void) RegisterOSFOverlayEvents();
		}
		if (animationAvailable && _osfSceneEventToken == 0) {
			(void) RegisterOSFNativeEvents();
		}
		bool loading{ false };
		EnvironmentIdentity environmentIdentity;
		std::optional<EnvironmentProbe> environmentProbe;
		bool environmentIdentityChanged{ false };
		{
			FrameProfiler::Scope scope{ profiler, PerfZone::kEnvironmentProbe };
			loading = _runtime->IsLoading();
			if (!loading) {
				environmentIdentity = _runtime->ReadEnvironmentIdentity();
				environmentIdentityChanged = environmentIdentity != _evidence.Identity();
				if (environmentIdentityChanged || _environmentProbeCountdown == 0) {
					environmentProbe = _runtime->ProbeEnvironment();
					environmentIdentityChanged =
						environmentProbe->identity != _evidence.Identity();
					_environmentProbeCountdown = _runtime->VisualSealed() ?
						kSealedEnvironmentProbePollFrames :
						kUnsealedEnvironmentProbePollFrames;
				} else {
					--_environmentProbeCountdown;
				}
			}
		}
		_environmentReportsAccepted.store(!loading, std::memory_order_release);
		if (loading != _wasLoading) {
			_wasLoading = loading;
			const auto epoch = _commandEpoch.fetch_add(
				1, std::memory_order_acq_rel) + 1;
			REX::INFO("[Command] lifecycle epoch {} on {} loading",
				epoch, loading ? "entering" : "leaving");
		}
		const auto commandEpoch = _commandEpoch.load(std::memory_order_acquire);

		std::scoped_lock lock{ _protocolLock };
		const bool previewWasActive = _studioPreview.active;
		if (previewWasActive) {
			InterruptReason reason = InterruptReason::kLoading;
			if (NowSeconds() >= _studioPreview.expiresAt ||
				loading ||
				(!loading && environmentIdentity != _studioPreview.identity) ||
				!_runtime->PlayerAvailableForTransition(0, reason)) {
				REX::WARN(
					"[Studio] helmet-preview lease expired or crossed a player/loading boundary");
				StopStudioHelmetPreviewOnMainThread();
			}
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
			DrainCommands(!loading, !loading && !previewWasActive, commandEpoch);
		}
		if (_studioPreview.active && IsExposed(_environmentClass)) {
			REX::WARN("[Studio] ending helmet-preview lease for confirmed exposure");
			StopStudioHelmetPreviewOnMainThread();
		}
		{
			FrameProfiler::Scope scope{ profiler, PerfZone::kProxyMaintenance };
			_runtime->TickProxyMaintenance(loading);
		}
		if (_studioPreview.active) {
			profiler.EndFrame();
			return;
		}
		if (const auto effect = _runtime->TickOverlayRoute(nowSeconds);
			effect.type != OverlayRouteEffectType::kNone) {
			(void)ApplyOverlayEffect(effect);
		}

		auto* player = RE::PlayerCharacter::GetSingleton();
		if (loading) {
			_activity.Reset();
		} else {
			UpdatePlayerActivity(player, nowSeconds);
		}

		auto status = _protocol->GetStatus();
		InterruptReason unavailableReason = InterruptReason::kLoading;
		const auto ownedSceneHandle = status.sceneHandle != 0 ?
			status.sceneHandle : status.helmetHoldSceneHandle;
		bool stable{};
		{
			FrameProfiler::Scope scope{ profiler, PerfZone::kAvailabilityCheck };
			stable = _runtime->PlayerAvailableForTransition(
				ownedSceneHandle, unavailableReason, _osfOverlayOwner != 0);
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

		// Smart mode is presentation-layer interception: observe a policy change,
		// restore the last committed state, then schedule the visual transition.
		{
			FrameProfiler::Scope scope{ profiler, PerfZone::kPolicyObservation };
			if (_settings.mode == BehaviorMode::kFollowGame &&
				!loading && !status.active && !_suppressPolicyObservation) {
				const TargetState observed = _runtime->VisualSealed() ?
					TargetState::kSealed : TargetState::kUnsealed;
				if (observed == status.stable && _confirmEnvironmentFromAdoption) {
					_confirmEnvironmentFromAdoption = false;
					if (!IsSealed(observed)) {
						_evidence.SetVanillaBreathableEvidence(true);
						ReclassifyEnvironment();
						REX::INFO(
							"[Policy] reconciled vanilla hide state supplied "
							"breathable evidence");
					}
				}
				if (observed != status.stable) {
					_confirmEnvironmentFromAdoption = false;
					_evidence.SetVanillaBreathableEvidence(!IsSealed(observed));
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
				.inCombat = _activity.InCombat(),
				.automaticUnsealHeld = _activity.AutomaticUnsealHeld(nowSeconds),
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

	bool RuntimeService::RegisterOSFOverlayEvents()
	{
		_osfOverlayOwner = _runtime->RegisterOverlayEventCallback(
			&RuntimeService::OnOSFOverlayEvent, this);
		if (_osfOverlayOwner != 0) {
			REX::INFO("[Runtime] registered OSF overlay owner (token {:#018x})",
				_osfOverlayOwner);
		}
		return _osfOverlayOwner != 0;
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

	bool RuntimeService::OnOSFOverlayEvent(
		const OSF::API::OSFOverlayEvent* a_event, void* a_context)
	{
		if (!a_event || a_event->size < sizeof(OSF::API::OSFOverlayEvent) || !a_context) {
			return false;
		}
		return static_cast<RuntimeService*>(a_context)->HandleOSFOverlayEvent(*a_event);
	}

	bool RuntimeService::HandleOSFOverlayEvent(
		const OSF::API::OSFOverlayEvent& a_event)
	{
		std::scoped_lock lock{ _protocolLock };
		if (!_protocol || !_runtime) return false;
		const auto effect = _runtime->ConsumeOverlayEvent(a_event, NowSeconds());
		return ApplyOverlayEffect(effect);
	}

	bool RuntimeService::ApplyOverlayEffect(const OverlayRouteEffect& a_effect)
	{
		if (!_protocol) return false;
		switch (a_effect.type) {
		case OverlayRouteEffectType::kNone:
			return false;
		case OverlayRouteEffectType::kCue:
			_protocol->OnCue(a_effect.handle, a_effect.value);
			return true;
		case OverlayRouteEffectType::kCommit:
			if (a_effect.value.empty()) return false;
			_protocol->OnCue(a_effect.handle, a_effect.value);
			_protocol->OnCue(a_effect.handle, "suitprotocol.transition.commit");
			return true;
		case OverlayRouteEffectType::kComplete:
			_protocol->OnSceneEnd(a_effect.handle, true);
			return true;
		case OverlayRouteEffectType::kFailed:
			_protocol->OnSceneEnd(a_effect.handle, false);
			return true;
		case OverlayRouteEffectType::kRequestStation:
			return false;
		}
		return false;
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
		if (a_event.equipped &&
			RE::TESForm::LookupByID<RE::TESObjectWEAP>(a_event.baseObject)) {
			REX::INFO("[Runtime] player equipped weapon {:08X}; interrupting helmet presentation",
				a_event.baseObject);
			QueueInterrupt(InterruptReason::kEquipmentChanged, false);
			return RE::BSEventNotifyControl::kContinue;
		}

		if (RE::TESForm::LookupByID<RE::TESObjectARMO>(a_event.baseObject)) {
			const auto equippedHelmet = _runtime ? _runtime->EquippedHelmetForm() : 0;
			const bool helmetChanged = a_event.baseObject == equippedHelmet ||
				(!a_event.equipped && equippedHelmet == 0);
			if (helmetChanged) {
				REX::INFO("[Runtime] player helmet equipment changed {:08X}; reconciling",
					a_event.baseObject);
				QueueReconcile();
			}
		}
		return RE::BSEventNotifyControl::kContinue;
	}

	RE::BSEventNotifyControl RuntimeService::ProcessEvent(
		const RE::TakeoffMenu_ExitShip&,
		RE::BSTEventSource<RE::TakeoffMenu_ExitShip>*)
	{
		REX::INFO("[ShipBoundary] cockpit Exit Ship selected");
		QueueShipExitIntent();
		return RE::BSEventNotifyControl::kContinue;
	}

	RE::BSEventNotifyControl RuntimeService::ProcessEvent(
		const RE::TESActorActivatedRefEvent& a_event,
		RE::BSTEventSource<RE::TESActorActivatedRefEvent>*)
	{
		auto* player = RE::PlayerCharacter::GetSingleton();
		auto* target = a_event.target.get();
		if (!player || a_event.actor.get() != player || !target) {
			return RE::BSEventNotifyControl::kContinue;
		}

		auto* playerShip = player->GetSpaceship(false);
		const auto base = target->GetBaseObject();
		if (!playerShip || !base || !base->Is(RE::FormType::kDOOR) ||
			IsReferenceLocked(target) || target->GetSpaceship(false) != playerShip) {
			return RE::BSEventNotifyControl::kContinue;
		}

		REX::INFO(
			"[ShipBoundary] player activated ship door {:08X} aboard {:08X}",
			target->GetFormID(),
			playerShip->GetFormID());
		QueueShipExitIntent();
		return RE::BSEventNotifyControl::kContinue;
	}

}
