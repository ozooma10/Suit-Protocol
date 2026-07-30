#pragma once

#include "Config.h"
#include "Core/EnvironmentClassifier.h"
#include "Core/Protocol.h"
#include "Core/RampDownAnticipation.h"
#include "Integration/StarfieldRuntime.h"

#include <atomic>
#include <mutex>
#include <variant>
#include <vector>

namespace SuitProtocol
{
	class RuntimeService final :
		public RE::BSTEventSink<RE::TESLoadGameEvent>,
		public RE::BSTEventSink<RE::Spaceship::RampDownEvent>
	{
	public:
		static RuntimeService& GetSingleton();

		void SetGameVersionVerified(bool a_verified);
		bool Initialize();
		void Tick();
		void QueueRequest(Request a_request);
		void QueueToggle();
		void QueueEnvironment(bool a_unsafe);
		void QueueEnvironment(EnvironmentClass a_environment);
		void QueueInterrupt(InterruptReason a_reason, bool a_forceDesired);
		void QueueReconcile();
		void QueueProxyHand();
		void QueueProxyStow();
		void QueueProxyClear();
		void QueueHelmetDiagnostics();
		void QueueProtocolDiagnostics();
		void QueuePerfDiagnostics();
		void QueueApplySettings(LiveSettings a_settings);
		[[nodiscard]] Status GetStatus() const;

		RE::BSEventNotifyControl ProcessEvent(
			const RE::TESLoadGameEvent&,
			RE::BSTEventSource<RE::TESLoadGameEvent>*) override;

		RE::BSEventNotifyControl ProcessEvent(
			const RE::Spaceship::RampDownEvent&,
			RE::BSTEventSource<RE::Spaceship::RampDownEvent>*) override;

	private:
		struct EnvironmentCommand
		{
			EnvironmentClass environment;
			std::uint64_t generation;
		};
		struct InterruptCommand { InterruptReason reason; bool forceDesired; };
		struct ApplySettingsCommand { LiveSettings settings; };

		enum class Action : std::uint8_t
		{
			kToggle,
			kReconcile,
			kRampDown,
			kProxyHand,
			kProxyStow,
			kProxyClear,
			kHelmetDiagnostics,
			kProtocolDiagnostics,
			kPerfDiagnostics
		};

		using Command = std::variant<Request, EnvironmentCommand,
			InterruptCommand, ApplySettingsCommand, Action>;

		RuntimeService() = default;
		void Enqueue(Command a_command);
		void DrainCommands(bool a_acceptEnvironmentReports);
		void Execute(Action a_action);
		void SubmitAutomaticSafeUnseal();
		void ApplyEnvironmentClassification(
			const EnvironmentClassification& a_classification);
		void ReclassifyEnvironment();
		void UpdateEnvironmentProbe(
			const EnvironmentProbe& a_probe, bool a_identityChanged);
		void ResetEnvironmentEvidence();
		[[nodiscard]] bool RegisterOSFNativeEvents();
		static void OnOSFSceneEvent(
			const OSF::API::OSFSceneEvent* a_event, void* a_context);
		void HandleOSFSceneEvent(const OSF::API::OSFSceneEvent& a_event);
		[[nodiscard]] static double NowSeconds();
		void QueueRampDown();
		void ObservePlayerShip(RE::PlayerCharacter* a_player);
		void UpdatePlayerActivity(
			RE::PlayerCharacter* a_player, double a_nowSeconds, bool a_resetMovement);
		void ResetPlayerActivity();
		void HandleRampDown();
		void LogProtocolDiagnostics();
		void LogPerfDiagnostics();

		Settings                           _settings;
		std::unique_ptr<StarfieldRuntime>  _runtime;
		std::unique_ptr<Protocol>          _protocol;
		std::mutex                         _commandLock;
		mutable std::recursive_mutex       _protocolLock;
		std::atomic_uint64_t               _environmentGeneration{ 1 };
		std::atomic_bool                   _environmentReportsAccepted{ true };
		RampDownAnticipation               _rampDownAnticipation;
		std::vector<Command>               _commands;
		std::optional<EnvironmentClass>     _explicitEnvironment;
		EnvironmentSource                   _environmentSource{ EnvironmentSource::kUnknown };
		EnvironmentIdentity                 _environmentIdentity;
		EnvironmentProbe                    _environmentProbe;
		bool                               _gameVersionVerified{ false };
		EnvironmentClass                   _environmentClass{ EnvironmentClass::kUnknown };
		std::uint16_t                      _environmentProbeCountdown{ 0 };
		bool                               _haveEnvironmentProbe{ false };
		bool                               _vanillaBreathableEvidence{ false };
		std::uint64_t                      _osfSceneEventToken{ 0 };
		bool                               _protocolDiagnosticsFollowup{ false };
		bool                               _initialized{ false };
		bool                               _suppressPolicyObservation{ false };
		bool                               _confirmEnvironmentFromAdoption{ false };
		bool                               _playerMoving{ false };
		bool                               _playerInCombat{ false };
		bool                               _playerWasInCombat{ false };
		bool                               _tacticalSealActive{ false };
		double                             _combatHoldUntil{ -1.0 };
		bool                               _havePlayerPosition{ false };
		RE::NiPoint3                       _lastPlayerPosition;
		bool                               _perfResetPending{ false };
	};
}
