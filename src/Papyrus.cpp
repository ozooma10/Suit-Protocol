#include "Papyrus.h"

#include "Core/Types.h"
#include "RuntimeService.h"

#include "REL/FHookStore.h"
#include "REL/THook.h"
#include "REX/FModule.h"

#include <cstring>

namespace SuitProtocol::Papyrus
{
    namespace
    {
        using VM = RE::BSScript::IVirtualMachine;
        using Action = RuntimeService::Action;
        constexpr std::string_view kScript = "SuitProtocolNative";
        // Verified 1.16.244: GameVM::Ctor (116472)+0x802 is the sole call to BindEverythingToScript (117899).
        // Gate surrounding instructions rather than CALL5::TARGET so multiple plugins chain cleanly.
        constexpr std::ptrdiff_t kBindCallOffset = 0x802;
        constexpr std::array<std::uint8_t, 3> kBindBefore{ 0x49, 0x8B, 0xCD };  // mov rcx, r13
        constexpr std::array<std::uint8_t, 3> kBindAfter{ 0x48, 0x83, 0x3D };   // cmp qword ptr [rip+...], 0

        using BindHook = REL::THook<void(VM**)>;
        std::optional<BindHook>& BindHookSlot()
        {
            (void)REL::FHookStore::GetSingleton();
            static std::optional<BindHook> hook;
            return hook;
        }

        std::atomic_bool g_boundFromHook{ false };

        void BindEverythingToScript(VM** vm)
        {
            (*BindHookSlot())(vm);
            if (vm && *vm) {
                Register(*vm);
                g_boundFromHook.store(true, std::memory_order_release);
            }
        }

        bool RequestState(VM&, std::uint32_t, std::monostate, bool sealed, std::int32_t kind, bool instant)
        {
            REX::INFO("[Papyrus] RequestState({}, kind {}, instant {})", sealed ? "SEALED" : "UNSEALED", kind, instant);
            if (!IsValidEnumValue<RequestKind>(kind)) {
                REX::WARN("[Papyrus] RequestState ignored invalid kind {}", kind);
                return false;
            }
            RuntimeService::Get().QueueRequest(Request{
                .target = TargetFor(sealed),
                .kind = static_cast<RequestKind>(kind),
                .instant = instant
            });
            return true;
        }

        bool ToggleManual(VM&, std::uint32_t, std::monostate)
        {
            REX::DEBUG("[Papyrus] ToggleManual()");
            RuntimeService::Get().QueueAction(Action::Toggle);
            return true;
        }

        bool ToggleHelmetHold(VM&, std::uint32_t, std::monostate)
        {
            REX::DEBUG("[Papyrus] ToggleHelmetHold()");
            RuntimeService::Get().QueueAction(Action::HelmetHold);
            return true;
        }

        void ForceReconciliation(VM&, std::uint32_t, std::monostate)
        {
            REX::DEBUG("[Papyrus] ForceReconciliation()");
            RuntimeService::Get().QueueReconcile();
        }

        HelmetStateReport HelmetStateOf(const RE::Actor* actor)
        {
            return RuntimeService::Get().HelmetState(actor ? actor->formID : kPlayerFormID);
        }

        std::int32_t GetHelmetState(VM&, std::uint32_t, std::monostate, RE::Actor* actor)
        {
            return HelmetStateOf(actor).state;
        }

        std::int32_t GetHelmetLocation(VM&, std::uint32_t, std::monostate, RE::Actor* actor)
        {
            return HelmetStateOf(actor).location;
        }

        bool IsHelmetOn(VM&, std::uint32_t, std::monostate, RE::Actor* actor)
        {
            return HelmetStateOf(actor).state == HelmetStateReport::kOn;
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
    }

    bool InstallBindHook()
    {
        auto& hook = BindHookSlot();
        if (hook) return hook->GetEnabled();
        const auto text = REX::FModule::GetExecutingModule().GetSection(".text");
        const auto ctor = RE::ID::GameVM::Ctor.address();
        const auto start = text.GetAddress();
        const auto end = start + text.GetSize();
        if (!ctor || ctor < start || ctor + kBindCallOffset + 8 > end) {
            REX::WARN("[Papyrus] GameVM::Ctor out of .text range; falling back to kPostDataLoad/TESLoadGameEvent binding");
            return false;
        }
        const auto* site = reinterpret_cast<const std::uint8_t*>(ctor + kBindCallOffset);
        if (std::memcmp(site - kBindBefore.size(), kBindBefore.data(), kBindBefore.size()) != 0 ||
            *site != 0xE8 ||
            std::memcmp(site + 5, kBindAfter.data(), kBindAfter.size()) != 0) {
            REX::WARN("[Papyrus] GameVM::Ctor+0x{:X} bind site mismatch; falling back to kPostDataLoad/TESLoadGameEvent binding",
                kBindCallOffset);
            return false;
        }
        hook.emplace("[Papyrus] BindEverythingToScript", RE::ID::GameVM::Ctor, kBindCallOffset, &BindEverythingToScript);
        if (!hook->Init() || !hook->Enable()) {
            hook.reset();
            REX::ERROR("[Papyrus] could not install GameVM bind hook; falling back to kPostDataLoad/TESLoadGameEvent binding");
            return false;
        }
        REX::DEBUG("[Papyrus] installed GameVM::Ctor bind hook");
        return true;
    }

    bool BindHookInstalled()
    {
        const auto& hook = BindHookSlot();
        return hook && hook->GetEnabled();
    }

    void Register(RE::BSScript::IVirtualMachine* vm)
    {
        vm->BindNativeMethod(kScript, "RequestState", &RequestState, false, false);
        vm->BindNativeMethod(kScript, "ToggleManual", &ToggleManual, false, false);
        vm->BindNativeMethod(kScript, "ToggleHelmetHold", &ToggleHelmetHold, false, false);
        vm->BindNativeMethod(kScript, "ForceReconciliation", &ForceReconciliation, false, false);
        vm->BindNativeMethod(kScript, "GetHelmetState", &GetHelmetState, false, false);
        vm->BindNativeMethod(kScript, "GetHelmetLocation", &GetHelmetLocation, false, false);
        vm->BindNativeMethod(kScript, "IsHelmetOn", &IsHelmetOn, false, false);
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
        REX::DEBUG("[Papyrus] registered natives on script '{}'", kScript);
    }

    bool Register()
    {
        auto* game = RE::GameVM::GetSingleton();
        auto* vm = game ? game->GetVM() : nullptr;
        if (!vm) return false;
        Register(vm);
        return true;
    }

    bool RegisterIfNeeded()
    {
        if (g_boundFromHook.load(std::memory_order_acquire)) return true;
        return Register();
    }
}
