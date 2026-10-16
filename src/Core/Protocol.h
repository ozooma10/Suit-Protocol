#pragma once

#include "Core/Runtime.h"

#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace SuitProtocol
{
	class Protocol
	{
	public:
		explicit Protocol(IRuntime& a_runtime, ProtocolConfig a_config = {});

		void Submit(Request a_request);
		[[nodiscard]] bool ToggleHelmetHold();
		void Tick(const Context& a_context);
		void OnCue(std::int32_t a_sceneHandle, std::string_view a_cue);
		void OnSceneEnd(std::int32_t a_sceneHandle, bool a_runtimeSucceeded);
		void Interrupt(InterruptReason a_reason, bool a_forceDesired = false);
		void Reconcile(std::optional<TargetState> a_forcedState = std::nullopt);
		// World replacement invalidates scene handles; never stop or restore the outgoing world.
		void ResetForLoad();
		void SetConfig(ProtocolConfig a_config);
		void SetEnvironment(EnvironmentClass a_environment);
		// A new vanilla presentation decision supersedes an earlier manual choice.
		void ClearManualOverride();

		[[nodiscard]] Status GetStatus() const;

	private:
		struct Snapshot
		{
			TargetState  stable{ TargetState::kSealed };
			bool         visualSealed{ true };
		};

		struct Transition
		{
			Request      request;
			Snapshot     snapshot;
			std::int32_t sceneHandle{ 0 };
			bool         committed{ false };
			bool         holdingHelmet{ false };
		};

		struct DeferredSceneEvent
		{
			std::int32_t sceneHandle{ 0 };
			std::string  cue;
			bool         sceneEnd{ false };
			bool         runtimeSucceeded{ false };
		};

		[[nodiscard]] bool CanStart(const Request& a_request, const Context& a_context);
		[[nodiscard]] bool NeedsCleanWindow(
			const Request& a_request, const Context& a_context) const;
		[[nodiscard]] bool AutomaticFallbackDue(
			const Request& a_request, const Context& a_context) const;
		void FallBackToInstant(TargetState a_target);
		[[nodiscard]] AnimationStyle ResolveStyle(
			const Request& a_request, const Context& a_context) const;
		void Start(const Request& a_request, const Context& a_context);
		void ReplayDeferredSceneEvents(std::int32_t a_sceneHandle);
		void Commit(Transition& a_transition);
		void Finish(TargetState a_target, bool a_restoreStow = true);
		void Abort(bool a_forceDesired, bool a_preserveHelmetHandoff = false);
		void EndHelmetHold(bool a_restoreStow);
		void Restore(const Snapshot& a_snapshot);
		void Queue(Request a_request);
		[[nodiscard]] static bool AtLeast(Priority a_lhs, Priority a_rhs);

		IRuntime&                 _runtime;
		ProtocolConfig            _config;
		Phase                     _phase{ Phase::kReconciling };
		TargetState               _stable{ TargetState::kSealed };
		TargetState               _desired{ TargetState::kSealed };
		std::optional<Request>     _pending;
		std::optional<Transition>  _active;
		std::int32_t               _helmetHoldSceneHandle{ 0 };
		bool                       _helmetHoldEntered{ false };
		double                     _safeSince{ -1.0 };
		double                     _lastFinishAt{ -std::numeric_limits<double>::infinity() };
		double                     _lastTickAt{ 0.0 };
		// When the current pending target was first seen by Tick; negative
		// until then, so a request queued before the first tick is not stale.
		double                     _pendingSince{ -1.0 };
		std::uint32_t              _automaticFallbacks{ 0 };
		EnvironmentClass           _environment{ EnvironmentClass::kUnknown };
		std::optional<TargetState> _manualOverride;
		std::vector<DeferredSceneEvent> _deferredSceneEvents;
		bool                       _sceneStartInProgress{ false };
	};
}
