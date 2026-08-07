#pragma once

#include "Config.h"
#include "Core/EnvironmentClassifier.h"
#include "Core/EnvironmentEvidenceTracker.h"
#include "Core/PlayerActivityTracker.h"
#include "Core/Protocol.h"
#include "Core/ShipBoundaryTracker.h"
#include "Integration/StarfieldRuntime.h"
#include "Integration/StudioHelmetPreviewAPI.h"

#include <atomic>
#include <functional>
#include <mutex>
#include <variant>
#include <vector>

namespace SuitProtocol
{
	class RuntimeService final :
		public RE::BSTEventSink<RE::TESLoadGameEvent>,
		public RE::BSTEventSink<RE::TESEquipEvent>,
		public RE::BSTEventSink<RE::TakeoffMenu_ExitShip>,
		public RE::BSTEventSink<RE::TESActorActivatedRefEvent>
	{
	public:
		static RuntimeService& GetSingleton();

		void SetGameVersionVerified(bool a_verified);
		bool Initialize();
		void Tick();
		void QueueRequest(Request a_request);
		void QueueToggle();
		void QueueHelmetHold();
		void QueueEnvironment(bool a_unsafe);
		void QueueEnvironment(EnvironmentClass a_environment);
		void QueueInterrupt(InterruptReason a_reason, bool a_forceDesired);
		void QueueReconcile();
		void QueueProxyStow();
		void QueueProxyClear();
		void QueueHelmetDiagnostics();
		void QueueProtocolDiagnostics();
		void QueuePerfDiagnostics();
		void QueueApplySettings(LiveSettings a_settings);
		[[nodiscard]] Status GetStatus() const;
		[[nodiscard]] bool BeginStudioHelmetPreview(
			const Studio::Setup& a_setup, std::string& a_error);
		[[nodiscard]] bool ApplyStudioHelmetState(
			Studio::HelmetState a_state, std::string& a_error);
		[[nodiscard]] bool RenewStudioHelmetPreview(
			std::uint32_t a_leaseMs, std::string& a_error);
		void StopStudioHelmetPreview();

		RE::BSEventNotifyControl ProcessEvent(
			const RE::TESLoadGameEvent&,
			RE::BSTEventSource<RE::TESLoadGameEvent>*) override;

		RE::BSEventNotifyControl ProcessEvent(
			const RE::TESEquipEvent&,
			RE::BSTEventSource<RE::TESEquipEvent>*) override;

		RE::BSEventNotifyControl ProcessEvent(
			const RE::TakeoffMenu_ExitShip&,
			RE::BSTEventSource<RE::TakeoffMenu_ExitShip>*) override;

		RE::BSEventNotifyControl ProcessEvent(
			const RE::TESActorActivatedRefEvent&,
			RE::BSTEventSource<RE::TESActorActivatedRefEvent>*) override;

	private:
		struct EnvironmentCommand
		{
			EnvironmentClass environment;
			std::uint64_t generation;
		};
		struct InterruptCommand { InterruptReason reason; bool forceDesired; };
		struct ApplySettingsCommand { LiveSettings settings; };
		enum class ReconcileOrigin : std::uint8_t
		{
			kForced,
			kLoad
		};
		struct ReconcileCommand { ReconcileOrigin origin; };

		enum class Action : std::uint8_t
		{
			kToggle,
			kHelmetHold,
			kShipExitIntent,
			kProxyStow,
			kProxyClear,
			kHelmetDiagnostics,
			kProtocolDiagnostics,
			kPerfDiagnostics
		};

		using Command = std::variant<Request, EnvironmentCommand,
			InterruptCommand, ApplySettingsCommand, ReconcileCommand, Action>;
		struct CommandEnvelope
		{
			Command command;
			std::uint64_t epoch{};
		};

		RuntimeService() = default;
		void Enqueue(Command a_command);
		void QueueLoadReconcile();
		void DrainCommands(bool a_acceptEnvironmentReports,
			bool a_acceptGameplayCommands, std::uint64_t a_epoch);
		void Execute(Action a_action);
		void ExecuteReconciliation(ReconcileOrigin a_origin);
		[[nodiscard]] bool AutomaticUnsealAllowed() const;
		void SubmitAutomaticSafeUnseal();
		void ApplyEnvironmentClassification(
			const EnvironmentClassification& a_classification);
		void ReclassifyEnvironment();
		void UpdateEnvironmentProbe(
			const EnvironmentProbe& a_probe, bool a_identityChanged);
		void HandleShipBoundary(const ShipBoundaryTransition& a_transition);
		void ResetEnvironmentEvidence();
		[[nodiscard]] bool RegisterOSFNativeEvents();
		[[nodiscard]] bool RegisterOSFOverlayEvents();
		static void OnOSFSceneEvent(
			const OSF::API::OSFSceneEvent* a_event, void* a_context);
		void HandleOSFSceneEvent(const OSF::API::OSFSceneEvent& a_event);
		static bool OnOSFOverlayEvent(
			const OSF::API::OSFOverlayEvent* a_event, void* a_context);
		[[nodiscard]] bool HandleOSFOverlayEvent(
			const OSF::API::OSFOverlayEvent& a_event);
		[[nodiscard]] bool ApplyOverlayEffect(const OverlayRouteEffect& a_effect);
		[[nodiscard]] static double NowSeconds();
		void QueueShipExitIntent();
		void UpdatePlayerActivity(
			RE::PlayerCharacter* a_player, double a_nowSeconds);
		void HandleShipExitIntent();
		void LogProtocolDiagnostics();
		void LogPerfDiagnostics();
		using StudioOperation = std::function<bool(std::string&)>;
		[[nodiscard]] bool InvokeStudioOperation(
			StudioOperation a_operation, std::string& a_error);
		[[nodiscard]] bool BeginStudioHelmetPreviewOnMainThread(
			const ValidatedStudioPreviewSetup& a_setup, std::string& a_error);
		[[nodiscard]] bool ApplyStudioHelmetStateOnMainThread(
			Studio::HelmetState a_state, std::string& a_error);
		[[nodiscard]] bool RenewStudioHelmetPreviewOnMainThread(
			std::uint32_t a_leaseMs, std::string& a_error);
		void StopStudioHelmetPreviewOnMainThread();

		Settings                           _settings;
		std::unique_ptr<StarfieldRuntime>  _runtime;
		std::unique_ptr<Protocol>          _protocol;
		std::mutex                         _commandLock;
		mutable std::recursive_mutex       _protocolLock;
		std::atomic_bool                   _environmentReportsAccepted{ true };
		std::atomic_bool                   _shipBoundaryAdoptionPending{ false };
		EnvironmentEvidenceTracker         _evidence;
		PlayerActivityTracker              _activity;
		ShipBoundaryTracker                _shipBoundary;
		std::vector<CommandEnvelope>       _commands;
		std::atomic<std::uint64_t>          _commandEpoch{ 1 };
		EnvironmentSource                   _environmentSource{ EnvironmentSource::kUnknown };
		bool                               _gameVersionVerified{ false };
		EnvironmentClass                   _environmentClass{ EnvironmentClass::kUnknown };
		std::uint16_t                      _environmentProbeCountdown{ 0 };
		std::uint64_t                      _osfSceneEventToken{ 0 };
		std::uint64_t                      _osfOverlayOwner{ 0 };
		bool                               _protocolDiagnosticsFollowup{ false };
		bool                               _initialized{ false };
		bool                               _suppressPolicyObservation{ false };
		bool                               _confirmEnvironmentFromAdoption{ false };
		bool                               _shipExitSealRequested{ false };
		bool                               _perfResetPending{ false };
		bool                               _wasLoading{ false };
		struct StudioPreview
		{
			bool active{};
			bool visualSealed{};
			bool stowedVisible{};
			double expiresAt{};
			EnvironmentIdentity identity;
		} _studioPreview;
	};
}
