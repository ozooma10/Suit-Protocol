#include "Papyrus.h"

#include "RuntimeService.h"

namespace SuitProtocol::Papyrus
{
    namespace
    {
        using VM = RE::BSScript::IVirtualMachine;
        using Action = RuntimeService::Action;
        constexpr std::string_view kScript = "SuitProtocolNative";
#ifdef SUIT_PROTOCOL_TEST_HOOKS
        void CockpitTest(VM&, std::uint32_t, std::monostate, std::int32_t action)
        { RuntimeService::Get().QueueCockpitTest(action); }
        void FollowerDelayTest(VM&, std::uint32_t, std::monostate, float seconds)
        { RuntimeService::Get().QueueFollowerDelayTest(seconds); }
        void CleanupDelayTest(VM&, std::uint32_t, std::monostate, float seconds)
        { RuntimeService::Get().QueueCleanupDelayTest(seconds); }
        void DepartureRaceTest(VM&, std::uint32_t, std::monostate, std::int32_t action)
        { RuntimeService::Get().QueueDepartureRaceTest(action); }
        void ApproachTest(VM&, std::uint32_t, std::monostate, float x0, float y0, float x1, float y1, float z, float seconds)
        { RuntimeService::Get().QueueApproachTest(x0, y0, x1, y1, z, seconds); }
#endif

        template <class Enum>
        Enum EnumOr(std::int32_t value, Enum fallback)
        {
            return IsValidEnumValue<Enum>(value) ? static_cast<Enum>(value) : fallback;
        }

        bool RequestState(VM&, std::uint32_t, std::monostate, bool sealed, std::int32_t reason, std::int32_t priority, std::int32_t style)
        {
            REX::INFO("[Papyrus] RequestState({}, reason {}, priority {}, style {})", sealed ? "SEALED" : "UNSEALED", reason, priority, style);
            const auto requestReason = EnumOr(reason, RequestReason::ExternalPolicy);
            RuntimeService::Get().QueueRequest(Request{
                .target = TargetFor(sealed),
                .reason = requestReason,
                .priority = IsValidPriority(priority) ? static_cast<Priority>(priority) : DefaultPriority(requestReason),
                .style = EnumOr(style, AnimationStyle::Full)
            });
            return true;
        }

        bool ToggleManual(VM&, std::uint32_t, std::monostate)
        {
            REX::INFO("[Papyrus] ToggleManual()");
            RuntimeService::Get().QueueAction(Action::Toggle);
            return true;
        }

        bool ToggleHelmetHold(VM&, std::uint32_t, std::monostate)
        {
            REX::INFO("[Papyrus] ToggleHelmetHold()");
            RuntimeService::Get().QueueAction(Action::HelmetHold);
            return true;
        }

        void SetEnvironmentUnsafe(VM&, std::uint32_t, std::monostate, bool unsafe)
        {
            REX::INFO("[Papyrus] SetEnvironmentUnsafe({})", unsafe);
            RuntimeService::Get().QueueEnvironment(unsafe ? EnvironmentClass::Exposed : EnvironmentClass::Breathable);
        }

        void SetEnvironmentState(VM&, std::uint32_t, std::monostate, std::int32_t environment)
        {
            if (!IsValidEnumValue<EnvironmentClass>(environment)) {
                REX::WARN("[Papyrus] SetEnvironmentState ignored invalid value {}", environment);
                return;
            }
            REX::INFO("[Papyrus] SetEnvironmentState({})", environment);
            RuntimeService::Get().QueueEnvironment(static_cast<EnvironmentClass>(environment));
        }

        void Interrupt(VM&, std::uint32_t, std::monostate, std::int32_t reason, bool forceDesired)
        {
            REX::INFO("[Papyrus] Interrupt(reason {}, force {})", reason, forceDesired);
            RuntimeService::Get().QueueInterrupt(EnumOr(reason, InterruptReason::Movement), forceDesired);
        }

        void ForceReconciliation(VM&, std::uint32_t, std::monostate)
        {
            REX::INFO("[Papyrus] ForceReconciliation()");
            RuntimeService::Get().QueueReconcile();
        }

        template <Action action, class Result>
        Result Queue(VM&, std::uint32_t, std::monostate)
        {
            RuntimeService::Get().QueueAction(action);
            if constexpr (!std::is_void_v<Result>) return Result{ true };
        }

        std::int32_t GetPhase(VM&, std::uint32_t, std::monostate)
        {
            const auto phase = static_cast<std::int32_t>(RuntimeService::Get().GetStatus().phase);
            REX::INFO("[Papyrus] GetPhase() -> {}", phase);
            return phase;
        }

        bool DebugBindCompanion(VM&, std::uint32_t, std::monostate, std::uint32_t actorID)
        {
            if (!actorID || actorID == 0x14) return false;
            RuntimeService::Get().QueueCompanion(RuntimeService::CompanionAction::Bind, actorID);
            return true;
        }

        bool DebugRequestCompanionState(VM&, std::uint32_t, std::monostate, std::uint32_t actorID, bool sealed)
        {
            if (!actorID || actorID == 0x14) return false;
            RuntimeService::Get().QueueCompanion(RuntimeService::CompanionAction::Request, actorID, sealed);
            return true;
        }

        void DebugReleaseCompanion(VM&, std::uint32_t, std::monostate, std::uint32_t actorID)
        {
            RuntimeService::Get().QueueCompanion(RuntimeService::CompanionAction::Release, actorID);
        }

        void ReportFollower(VM&, std::uint32_t, std::monostate, std::int32_t token, std::uint32_t actor, std::int32_t state)
        {
            if (token <= 0 || state < 0 || state > 3) return;
            RuntimeService::Get().QueueFollowerReport(token, actor, static_cast<FollowerState>(state));
        }

        void ReportDeparture(VM&, std::uint32_t, std::monostate, std::int32_t token, std::uint32_t cell,
            std::uint32_t door, bool accessible)
        {
            if (token > 0) RuntimeService::Get().QueueDepartureReport(token, cell, door, accessible);
        }

        void ReportAirlock(VM&, std::uint32_t, std::monostate, std::int32_t token, std::uint32_t cell,
            std::uint32_t volume, std::uint32_t outsideDoor, std::int32_t insideState, std::int32_t outsideState,
            bool inChamber, std::uint32_t companion)
        {
            if (token > 0) RuntimeService::Get().QueueAirlockReport(token, cell,
                { volume, outsideDoor, companion, insideState, outsideState, inChamber });
        }
    }

    void Register(RE::BSScript::IVirtualMachine* vm)
    {
#ifdef SUIT_PROTOCOL_TEST_HOOKS
        vm->BindNativeMethod("SuitProtocolCockpitTest", "Dispatch", &CockpitTest, false, false);
        vm->BindNativeMethod("SuitProtocolCockpitTest", "DelayFollowerReports", &FollowerDelayTest, false, false);
        vm->BindNativeMethod("SuitProtocolCockpitTest", "DelayCleanup", &CleanupDelayTest, false, false);
        vm->BindNativeMethod("SuitProtocolCockpitTest", "Path", &ApproachTest, false, false);
        vm->BindNativeMethod("SuitProtocolCockpitTest", "DepartureRace", &DepartureRaceTest, false, false);
#endif
        vm->BindNativeMethod(kScript, "RequestState", &RequestState, false, false);
        vm->BindNativeMethod(kScript, "ToggleManual", &ToggleManual, false, false);
        vm->BindNativeMethod(kScript, "ToggleHelmetHold", &ToggleHelmetHold, false, false);
        vm->BindNativeMethod(kScript, "SetEnvironmentUnsafe", &SetEnvironmentUnsafe, false, false);
        vm->BindNativeMethod(kScript, "SetEnvironmentState", &SetEnvironmentState, false, false);
        vm->BindNativeMethod(kScript, "Interrupt", &Interrupt, false, false);
        vm->BindNativeMethod(kScript, "ForceReconciliation", &ForceReconciliation, false, false);
        vm->BindNativeMethod(kScript, "DebugStowProxy", &Queue<Action::ProxyStow, bool>, false, false);
        vm->BindNativeMethod(kScript, "DebugClearProxies", &Queue<Action::ProxyClear, bool>, false, false);
        vm->BindNativeMethod(kScript, "DebugDumpHelmet", &Queue<Action::HelmetDiagnostics, void>, false, false);
        vm->BindNativeMethod(kScript, "DebugDumpProtocol", &Queue<Action::ProtocolDiagnostics, void>, false, false);
        vm->BindNativeMethod(kScript, "DebugDumpPerf", &Queue<Action::PerfDiagnostics, void>, false, false);
        vm->BindNativeMethod(kScript, "GetPhase", &GetPhase, false, false);
        vm->BindNativeMethod(kScript, "DebugBindCompanion", &DebugBindCompanion, false, false);
        vm->BindNativeMethod(kScript, "DebugRequestCompanionState", &DebugRequestCompanionState, false, false);
        vm->BindNativeMethod(kScript, "DebugReleaseCompanion", &DebugReleaseCompanion, false, false);
        vm->BindNativeMethod(kScript, "DebugDumpCompanion", &Queue<Action::CompanionDiagnostics, void>, false, false);
        vm->BindNativeMethod(kScript, "ReportFollower", &ReportFollower, false, false);
        vm->BindNativeMethod(kScript, "ReportDeparture", &ReportDeparture, false, false);
        vm->BindNativeMethod(kScript, "ReportAirlock", &ReportAirlock, false, false);
        REX::INFO("[Papyrus] registered natives on script '{}'", kScript);
    }

    bool Register()
    {
        auto* game = RE::GameVM::GetSingleton();
        auto* vm = game ? game->GetVM() : nullptr;
        if (!vm) return false;
        Register(vm);
        return true;
    }
}
