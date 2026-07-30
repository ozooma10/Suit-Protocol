#pragma once

#include "Config.h"
#include "Core/Protocol.h"
#include "Core/RampDownAnticipation.h"
#include "Integration/StarfieldRuntime.h"

#include <deque>
#include <mutex>
#include <variant>

namespace SuitProtocol
{
	class RuntimeService final :
		public RE::BSTEventSink<RE::TESLoadGameEvent>,
		public RE::BSTEventSink<RE::Spaceship::RampDownEvent>
	{
	public:
		static RuntimeService& GetSingleton();

		// Call from SFSE_PLUGIN_LOAD, before Initialize(). Hooks pinned to an
		// address-library ID only bind on the build their ID was proven against;
		// resolving one the running library lacks terminates the process.
		void SetGameVersionVerified(bool a_verified);
		bool Initialize();
		void Tick();
		void QueueRequest(Request a_request);
		void QueueToggle();
		void QueueEnvironment(bool a_unsafe);
		void QueueCue(std::int32_t a_handle, std::string a_cue);
		void QueueSceneEnd(std::int32_t a_handle, bool a_success);
		void QueueInterrupt(InterruptReason a_reason, bool a_forceDesired);
		void QueueReconcile();
		void QueueProxyHand();
		void QueueProxyStow();
		void QueueProxyClear();
		void QueueHelmetDiagnostics();
		void QueueApplySettings(LiveSettings a_settings);
		[[nodiscard]] Status GetStatus() const;

		RE::BSEventNotifyControl ProcessEvent(
			const RE::TESLoadGameEvent&,
			RE::BSTEventSource<RE::TESLoadGameEvent>*) override;

		RE::BSEventNotifyControl ProcessEvent(
			const RE::Spaceship::RampDownEvent&,
			RE::BSTEventSource<RE::Spaceship::RampDownEvent>*) override;

	private:
		struct ToggleCommand {};
		struct EnvironmentCommand { bool unsafe; };
		struct CueCommand { std::int32_t handle; std::string cue; };
		struct EndCommand { std::int32_t handle; bool success; };
		struct InterruptCommand { InterruptReason reason; bool forceDesired; };
		struct ReconcileCommand {};
		struct ProxyHandCommand {};
		struct RampDownCommand {};
		struct ProxyStowCommand {};
		struct ProxyClearCommand {};
		struct HelmetDiagnosticsCommand {};
		struct ApplySettingsCommand { LiveSettings settings; };
		using Command = std::variant<Request, ToggleCommand, EnvironmentCommand,
			CueCommand, EndCommand, InterruptCommand, ReconcileCommand,
			RampDownCommand, ProxyHandCommand, ProxyStowCommand, ProxyClearCommand,
			HelmetDiagnosticsCommand, ApplySettingsCommand>;

		RuntimeService() = default;
		void DrainCommands();
		// Shared by the safe-environment edge and by the settings live-apply,
		// so enabling autoUnsealWhenSafe while already safe is not inert.
		// Caller holds _protocolLock and has checked !_environmentUnsafe.
		void SubmitAutomaticSafeUnseal();
		[[nodiscard]] bool RegisterOSFBridge();
		[[nodiscard]] static double NowSeconds();
		void QueueRampDown();
		void ObservePlayerShip(RE::PlayerCharacter* a_player);
		void HandleRampDown();

		Settings                           _settings;
		std::unique_ptr<StarfieldRuntime>  _runtime;
		std::unique_ptr<Protocol>          _protocol;
		mutable std::mutex                 _commandLock;
		mutable std::mutex                 _protocolLock;
		RampDownAnticipation               _rampDownAnticipation;
		std::deque<Command>                _commands;
		bool                               _gameVersionVerified{ false };
		bool                               _environmentUnsafe{ false };
		bool                               _bridgeInitialized{ false };
		bool                               _initialized{ false };
		bool                               _suppressPolicyObservation{ false };
	};
}
