#pragma once

#include "Config.h"
#include "Core/Protocol.h"
#include "Integration/StarfieldRuntime.h"

#include <deque>
#include <mutex>
#include <variant>

namespace SuitProtocol
{
	class RuntimeService final :
		public RE::BSTEventSink<RE::TESLoadGameEvent>
	{
	public:
		static RuntimeService& GetSingleton();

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
		[[nodiscard]] Status GetStatus() const;

		RE::BSEventNotifyControl ProcessEvent(
			const RE::TESLoadGameEvent&,
			RE::BSTEventSource<RE::TESLoadGameEvent>*) override;

	private:
		struct ToggleCommand {};
		struct EnvironmentCommand { bool unsafe; };
		struct CueCommand { std::int32_t handle; std::string cue; };
		struct EndCommand { std::int32_t handle; bool success; };
		struct InterruptCommand { InterruptReason reason; bool forceDesired; };
		struct ReconcileCommand {};
		struct ProxyHandCommand {};
		struct ProxyStowCommand {};
		struct ProxyClearCommand {};
		struct HelmetDiagnosticsCommand {};
		using Command = std::variant<Request, ToggleCommand, EnvironmentCommand,
			CueCommand, EndCommand, InterruptCommand, ReconcileCommand,
			ProxyHandCommand, ProxyStowCommand, ProxyClearCommand,
			HelmetDiagnosticsCommand>;

		RuntimeService() = default;
		void DrainCommands();
		[[nodiscard]] bool RegisterOSFBridge();
		[[nodiscard]] static double NowSeconds();

		Settings                           _settings;
		std::unique_ptr<StarfieldRuntime>  _runtime;
		std::unique_ptr<Protocol>          _protocol;
		mutable std::mutex                 _commandLock;
		mutable std::mutex                 _protocolLock;
		std::deque<Command>                _commands;
		bool                               _environmentUnsafe{ false };
		bool                               _bridgeInitialized{ false };
		bool                               _initialized{ false };
		bool                               _suppressPolicyObservation{ false };
	};
}
