#include "Papyrus.h"

#include "RuntimeService.h"

namespace SuitProtocol::Papyrus
{
	namespace
	{
		using VM = RE::BSScript::IVirtualMachine;
		constexpr std::string_view kScript = "SuitProtocolNative";

		bool RequestState(
			VM&, std::uint32_t, std::monostate, bool a_sealed,
			std::int32_t a_reason, std::int32_t a_priority, std::int32_t a_style)
		{
			REX::INFO("[Papyrus] RequestState({}, reason {}, priority {}, style {})",
				a_sealed ? "SEALED" : "UNSEALED", a_reason, a_priority, a_style);
			const auto reason = a_reason >= 0 && a_reason <= 6 ?
				static_cast<RequestReason>(a_reason) : RequestReason::kExternalPolicy;
			const auto style = a_style >= 0 && a_style <= 2 ?
				static_cast<AnimationStyle>(a_style) : AnimationStyle::kFull;
			const auto priority = a_priority >= 10 && a_priority <= 60 ?
				static_cast<Priority>(a_priority) : DefaultPriority(reason);
			RuntimeService::GetSingleton().QueueRequest(Request{
				.target = a_sealed ? TargetState::kSealed : TargetState::kUnsealed,
				.reason = reason,
				.priority = priority,
				.style = style
			});
			return true;
		}

		bool ToggleManual(VM&, std::uint32_t, std::monostate)
		{
			REX::INFO("[Papyrus] ToggleManual()");
			RuntimeService::GetSingleton().QueueToggle();
			return true;
		}

		void SetEnvironmentUnsafe(
			VM&, std::uint32_t, std::monostate, bool a_unsafe)
		{
			REX::INFO("[Papyrus] SetEnvironmentUnsafe({})", a_unsafe);
			RuntimeService::GetSingleton().QueueEnvironment(a_unsafe);
		}

		void SetEnvironmentState(
			VM&, std::uint32_t, std::monostate, std::int32_t a_environment)
		{
			if (a_environment < 0 || a_environment > 2) {
				REX::WARN("[Papyrus] SetEnvironmentState ignored invalid value {}",
					a_environment);
				return;
			}
			const auto environment = static_cast<EnvironmentClass>(a_environment);
			REX::INFO("[Papyrus] SetEnvironmentState({})", a_environment);
			RuntimeService::GetSingleton().QueueEnvironment(environment);
		}

		void OnOSFEvent(
			VM&, std::uint32_t, std::monostate, std::int32_t a_handle,
			std::int32_t a_eventType, RE::BSFixedString a_cue, std::int32_t a_result)
		{
			if (a_eventType == 4) {
				RuntimeService::GetSingleton().QueueCue(a_handle, a_cue.c_str());
			} else if (a_eventType == 16) {
				RuntimeService::GetSingleton().QueueSceneEnd(a_handle, a_result == 0);
			}
		}

		void Interrupt(
			VM&, std::uint32_t, std::monostate,
			std::int32_t a_reason, bool a_forceDesired)
		{
			REX::INFO("[Papyrus] Interrupt(reason {}, force {})",
				a_reason, a_forceDesired);
			const auto reason = a_reason >= 0 && a_reason <= 10 ?
				static_cast<InterruptReason>(a_reason) : InterruptReason::kMovement;
			RuntimeService::GetSingleton().QueueInterrupt(reason, a_forceDesired);
		}

		void ForceReconciliation(VM&, std::uint32_t, std::monostate)
		{
			REX::INFO("[Papyrus] ForceReconciliation()");
			RuntimeService::GetSingleton().QueueReconcile();
		}

		bool DebugShowHandProxy(VM&, std::uint32_t, std::monostate)
		{
			RuntimeService::GetSingleton().QueueProxyHand();
			return true;
		}

		bool DebugStowProxy(VM&, std::uint32_t, std::monostate)
		{
			RuntimeService::GetSingleton().QueueProxyStow();
			return true;
		}

		bool DebugClearProxies(VM&, std::uint32_t, std::monostate)
		{
			RuntimeService::GetSingleton().QueueProxyClear();
			return true;
		}

		void DebugDumpHelmet(VM&, std::uint32_t, std::monostate)
		{
			RuntimeService::GetSingleton().QueueHelmetDiagnostics();
		}

		void DebugDumpProtocol(VM&, std::uint32_t, std::monostate)
		{
			RuntimeService::GetSingleton().QueueProtocolDiagnostics();
		}

		void DebugDumpPerf(VM&, std::uint32_t, std::monostate)
		{
			RuntimeService::GetSingleton().QueuePerfDiagnostics();
		}

		std::int32_t GetPhase(VM&, std::uint32_t, std::monostate)
		{
			const auto phase = static_cast<std::int32_t>(
				RuntimeService::GetSingleton().GetStatus().phase);
			REX::INFO("[Papyrus] GetPhase() -> {}", phase);
			return phase;
		}
	}

	void Register(RE::BSScript::IVirtualMachine* a_vm)
	{
		a_vm->BindNativeMethod(kScript, "RequestState", &RequestState, false, false);
		a_vm->BindNativeMethod(kScript, "ToggleManual", &ToggleManual, false, false);
		a_vm->BindNativeMethod(kScript, "SetEnvironmentUnsafe", &SetEnvironmentUnsafe, false, false);
		a_vm->BindNativeMethod(kScript, "SetEnvironmentState", &SetEnvironmentState, false, false);
		a_vm->BindNativeMethod(kScript, "OnOSFEvent", &OnOSFEvent, false, false);
		a_vm->BindNativeMethod(kScript, "Interrupt", &Interrupt, false, false);
		a_vm->BindNativeMethod(kScript, "ForceReconciliation", &ForceReconciliation, false, false);
		a_vm->BindNativeMethod(kScript, "DebugShowHandProxy", &DebugShowHandProxy, false, false);
		a_vm->BindNativeMethod(kScript, "DebugStowProxy", &DebugStowProxy, false, false);
		a_vm->BindNativeMethod(kScript, "DebugClearProxies", &DebugClearProxies, false, false);
		a_vm->BindNativeMethod(kScript, "DebugDumpHelmet", &DebugDumpHelmet, false, false);
		a_vm->BindNativeMethod(kScript, "DebugDumpProtocol", &DebugDumpProtocol, false, false);
		a_vm->BindNativeMethod(kScript, "DebugDumpPerf", &DebugDumpPerf, false, false);
		a_vm->BindNativeMethod(kScript, "GetPhase", &GetPhase, false, false);
		REX::INFO("[Papyrus] registered natives on script '{}'", kScript);
	}

	bool Register()
	{
		auto* game = RE::GameVM::GetSingleton();
		auto* vm = game ? game->GetVM() : nullptr;
		if (!vm) {
			return false;
		}
		Register(vm);
		return true;
	}
}
