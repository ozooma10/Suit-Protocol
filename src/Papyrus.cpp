#include "Papyrus.h"

#include "RuntimeService.h"
#include "Integration/FirstPersonHelmet.h"
#include "Core/Types.h"

namespace SuitProtocol::Papyrus
{
    namespace
    {
        using VM = RE::BSScript::IVirtualMachine;
        using Action = RuntimeService::Action;
        constexpr std::string_view kScript = "SuitProtocolNative";

        bool RequestState(VM&, std::uint32_t, std::monostate, bool sealed, std::int32_t kind, bool instant)
        {
            REX::INFO("[Papyrus] RequestState({}, kind {}, instant {})", sealed ? "SEALED" : "UNSEALED", kind, instant);
            if (!IsValidEnumValue<RequestKind>(kind)) {
                REX::WARN("[Papyrus] RequestState ignored invalid kind {}", kind);
                return false;
            }
            const auto requestKind = static_cast<RequestKind>(kind);
            if (!sealed && requestKind == RequestKind::Exposure) {
                REX::WARN("[Papyrus] RequestState ignored an unseal with sealing-only kind {}", kind);
                return false;
            }
            RuntimeService::Get().QueueRequest(Request{ .target = TargetFor(sealed), .kind = requestKind, .instant = instant });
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

        void SetEnvironmentState(VM&, std::uint32_t, std::monostate, std::int32_t environment)
        {
            if (!IsValidEnumValue<EnvironmentClass>(environment)) {
                REX::WARN("[Papyrus] SetEnvironmentState ignored invalid value {}", environment);
                return;
            }
            REX::INFO("[Papyrus] SetEnvironmentState({})", environment);
            RuntimeService::Get().QueueEnvironment(static_cast<EnvironmentClass>(environment));
        }

        void ForceReconciliation(VM&, std::uint32_t, std::monostate)
        {
            REX::INFO("[Papyrus] ForceReconciliation()");
            RuntimeService::Get().QueueReconcile();
        }

        template <Action action>
        void Queue(VM&, std::uint32_t, std::monostate)
        {
            RuntimeService::Get().QueueAction(action);
        }

        bool DebugBindCompanion(VM&, std::uint32_t, std::monostate, std::uint32_t actorID)
        {
            if (!actorID || actorID == kPlayerFormID) return false;
            RuntimeService::Get().QueueCompanion(RuntimeService::CompanionAction::Bind, actorID);
            return true;
        }

        bool DebugRequestCompanionState(VM&, std::uint32_t, std::monostate, std::uint32_t actorID, bool sealed)
        {
            if (!actorID || actorID == kPlayerFormID) return false;
            RuntimeService::Get().QueueCompanion(RuntimeService::CompanionAction::Request, actorID, sealed);
            return true;
        }

        void DebugReleaseCompanion(VM&, std::uint32_t, std::monostate, std::uint32_t actorID)
        {
            RuntimeService::Get().QueueCompanion(RuntimeService::CompanionAction::Release, actorID);
        }

        bool IsFollowerWatchCurrent(VM&, std::uint32_t, std::monostate, std::int32_t token)
        {
            return RuntimeService::Get().IsFollowerWatchCurrent(token);
        }

        void ReportFollowerWatch(VM&, std::uint32_t, std::monostate, std::int32_t token, bool ready, std::vector<std::uint32_t> actors)
        {
            RuntimeService::Get().QueueFollowerWatch(token, ready, std::move(actors));
        }

        void ReportFollowers(VM&, std::uint32_t, std::monostate, std::int32_t token, bool available,
            std::vector<std::uint32_t> following, std::vector<std::uint32_t> waiting)
        {
            if (token <= 0) return;
            FollowerSnapshot snapshot;
            if (available) {
                snapshot.emplace();
                for (auto id : following) snapshot->emplace(id, FollowerState::Following);
                for (auto id : waiting) snapshot->insert_or_assign(id, FollowerState::Waiting);
            }
            RuntimeService::Get().QueueFollowerReport(token, std::move(snapshot));
        }

        void ReportDeparture(VM&, std::uint32_t, std::monostate, std::int32_t token, std::uint32_t cell,
            std::uint32_t door, bool accessible)
        {
            if (token > 0) RuntimeService::Get().QueueDepartureReport(token, cell, door, accessible);
        }

        void ReportAirlock(VM&, std::uint32_t, std::monostate, std::int32_t token, std::uint32_t cell,
            std::uint32_t volume, std::uint32_t outsideDoor, std::int32_t insideState, std::int32_t outsideState,
            bool inChamber, std::vector<std::uint32_t> companions)
        {
            if (token > 0) RuntimeService::Get().QueueAirlockReport(token, cell,
                { volume, outsideDoor, std::move(companions), insideState, outsideState, inChamber });
        }
    }

    void Register(RE::BSScript::IVirtualMachine* vm)
    {
        RegisterTestHooks(vm);
        FirstPersonHelmet::Register(vm);
        vm->BindNativeMethod(kScript, "RequestState", &RequestState, false, false);
        vm->BindNativeMethod(kScript, "ToggleManual", &ToggleManual, false, false);
        vm->BindNativeMethod(kScript, "ToggleHelmetHold", &ToggleHelmetHold, false, false);
        vm->BindNativeMethod(kScript, "SetEnvironmentState", &SetEnvironmentState, false, false);
        vm->BindNativeMethod(kScript, "ForceReconciliation", &ForceReconciliation, false, false);
        vm->BindNativeMethod(kScript, "DebugDumpHelmet", &Queue<Action::HelmetDiagnostics>, false, false);
        vm->BindNativeMethod(kScript, "DebugDumpProtocol", &Queue<Action::ProtocolDiagnostics>, false, false);
        vm->BindNativeMethod(kScript, "DebugDumpPerf", &Queue<Action::PerfDiagnostics>, false, false);
        vm->BindNativeMethod(kScript, "DebugBindCompanion", &DebugBindCompanion, false, false);
        vm->BindNativeMethod(kScript, "DebugRequestCompanionState", &DebugRequestCompanionState, false, false);
        vm->BindNativeMethod(kScript, "DebugReleaseCompanion", &DebugReleaseCompanion, false, false);
        vm->BindNativeMethod(kScript, "DebugDumpCompanion", &Queue<Action::CompanionDiagnostics>, false, false);
        vm->BindNativeMethod(kScript, "ReportFollowers", &ReportFollowers, false, false);
        vm->BindNativeMethod(kScript, "IsFollowerWatchCurrent", &IsFollowerWatchCurrent, false, false);
        vm->BindNativeMethod(kScript, "ReportFollowerWatch", &ReportFollowerWatch, false, false);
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
