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
			const auto reason = IsValidEnumValue<RequestReason>(a_reason) ?
				static_cast<RequestReason>(a_reason) : RequestReason::kExternalPolicy;
			const auto style = IsValidEnumValue<AnimationStyle>(a_style) ?
				static_cast<AnimationStyle>(a_style) : AnimationStyle::kFull;
			const auto priority = IsValidPriority(a_priority) ?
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

		bool ToggleHelmetHold(VM&, std::uint32_t, std::monostate)
		{
			REX::INFO("[Papyrus] ToggleHelmetHold()");
			RuntimeService::GetSingleton().QueueHelmetHold();
			return true;
		}

		void DebugPreviewLinRemoval(VM&, std::uint32_t, std::monostate)
		{
			RuntimeService::GetSingleton().QueueLinRemovalPreview();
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
			if (!IsValidEnumValue<EnvironmentClass>(a_environment)) {
				REX::WARN("[Papyrus] SetEnvironmentState ignored invalid value {}",
					a_environment);
				return;
			}
			const auto environment = static_cast<EnvironmentClass>(a_environment);
			REX::INFO("[Papyrus] SetEnvironmentState({})", a_environment);
			RuntimeService::GetSingleton().QueueEnvironment(environment);
		}

		void Interrupt(
			VM&, std::uint32_t, std::monostate,
			std::int32_t a_reason, bool a_forceDesired)
		{
			REX::INFO("[Papyrus] Interrupt(reason {}, force {})",
				a_reason, a_forceDesired);
			const auto reason = IsValidEnumValue<InterruptReason>(a_reason) ?
				static_cast<InterruptReason>(a_reason) : InterruptReason::kMovement;
			RuntimeService::GetSingleton().QueueInterrupt(reason, a_forceDesired);
		}

		void ForceReconciliation(VM&, std::uint32_t, std::monostate)
		{
			REX::INFO("[Papyrus] ForceReconciliation()");
			RuntimeService::GetSingleton().QueueReconcile();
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
		a_vm->BindNativeMethod(kScript, "ToggleHelmetHold", &ToggleHelmetHold, false, false);
		a_vm->BindNativeMethod(kScript, "DebugPreviewLinRemoval", &DebugPreviewLinRemoval, false, false);
		a_vm->BindNativeMethod(kScript, "SetEnvironmentUnsafe", &SetEnvironmentUnsafe, false, false);
		a_vm->BindNativeMethod(kScript, "SetEnvironmentState", &SetEnvironmentState, false, false);
		a_vm->BindNativeMethod(kScript, "Interrupt", &Interrupt, false, false);
		a_vm->BindNativeMethod(kScript, "ForceReconciliation", &ForceReconciliation, false, false);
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
