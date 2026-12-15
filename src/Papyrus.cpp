#include "Papyrus.h"

#include "Core/PapyrusHelmetVisibility.h"
#include "Core/Types.h"
#include "Integration/ApparelVisibilityHook.h"
#include "RuntimeService.h"

#include "RE/S/Script.h"
#include "REL/FHookStore.h"
#include "REL/THook.h"
#include "REX/CAST.h"

#include <span>

namespace SuitProtocol::Papyrus
{
    namespace
    {
        using VM = RE::BSScript::IVirtualMachine;
        using Action = RuntimeService::Action;
        constexpr std::string_view kScript = "SuitProtocolNative";
        // GameVM::Ctor (116472)+0x802 calls BindEverythingToScript (117899).
        constexpr std::ptrdiff_t kBindCallOffset = 0x802;

        using BindHook = REL::THook<void(VM**)>;
        std::optional<BindHook>& BindHookSlot()
        {
            (void)REL::FHookStore::GetSingleton();
            static std::optional<BindHook> hook;
            return hook;
        }

        // Steam 1.16.244 ConditionForm.IsTrue calls TESCondition::IsTrue (71422)
        // here, after the form's forced-result path. Leave native condition callers alone.
        constexpr REL::ID kConditionIsTrue{ 114781 };
        constexpr std::ptrdiff_t kEvaluateCall = 0x59;
        static_assert(offsetof(RE::BGSConditionForm, conditions) == 0x38);
        static_assert(offsetof(RE::ConditionCheckParams, actionRef) == 0);

        // CommonLib treats unresolved IDs as fatal. Check the optional call site
        // in the loaded v5 table before constructing the hook.
        struct ConditionSite : REL::IDDB
        {
            static bool Verified()
            {
                using View = std::span<std::uint32_t> (REL::IDDB::*)() const noexcept;
                const auto view = static_cast<View>(&ConditionSite::get_id2offset<std::uint32_t>);
                const auto offsets = (REL::IDDB::GetSingleton()->*view)();
                constexpr auto id = kConditionIsTrue.id();
                if (id >= offsets.size() || offsets[id] != 0x1F05F90) return false;
                const auto code = REX::FModule::GetExecutingModule().GetSection(".text");
                const auto start = static_cast<std::uintptr_t>(code.GetOffset());
                const auto call = static_cast<std::uintptr_t>(offsets[id]) + kEvaluateCall;
                return call >= start && call + 5 <= start + code.GetSize();
            }
        };

        using ConditionHook = REL::THook<bool(const RE::TESCondition*, RE::ConditionCheckParams*, void*)>;
        std::optional<ConditionHook>& ConditionHookSlot()
        {
            (void)REL::FHookStore::GetSingleton();
            static std::optional<ConditionHook> hook;
            return hook;
        }

        bool EvaluatePapyrusCondition(const RE::TESCondition* conditions, RE::ConditionCheckParams* params, void* scratch) noexcept
        {
            bool original = false;
            try {
                // This call always receives the embedded BGSConditionForm::conditions.
                const auto* form = REX::ADJUST_POINTER<RE::BGSConditionForm>(
                    conditions, -static_cast<std::ptrdiff_t>(offsetof(RE::BGSConditionForm, conditions)));
                const bool playerHelmet = form && params && params->actionRef &&
                    IsPlayerHelmetCondition(form->formID, params->actionRef->formID);
                original = (*ConditionHookSlot())(conditions, params, scratch);
                if (playerHelmet) {
                    return ResolvePlayerHelmetCondition(original, RuntimeService::Get().FavoriteHelmetState(),
                        ApparelVisibilityHook::CurrentOverride(kPlayerFormID));
                }
            } catch (...) {
                return original;
            }
            return original;
        }

        void Bind(VM& vm);

        void BindEverythingToScript(VM** vm)
        {
            (*BindHookSlot())(vm);
            if (vm && *vm) {
                Bind(**vm);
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

        void Bind(VM& vm)
        {
            vm.BindNativeMethod(kScript, "RequestState", &RequestState, false, false);
            vm.BindNativeMethod(kScript, "ToggleManual", &ToggleManual, false, false);
            vm.BindNativeMethod(kScript, "ToggleHelmetHold", &ToggleHelmetHold, false, false);
            vm.BindNativeMethod(kScript, "ForceReconciliation", &ForceReconciliation, false, false);
            vm.BindNativeMethod(kScript, "GetHelmetState", &GetHelmetState, false, false);
            vm.BindNativeMethod(kScript, "GetHelmetLocation", &GetHelmetLocation, false, false);
            vm.BindNativeMethod(kScript, "IsHelmetOn", &IsHelmetOn, false, false);
            vm.BindNativeMethod(kScript, "DebugDumpHelmet", &Queue<Action::HelmetDiagnostics>, false, false);
            vm.BindNativeMethod(kScript, "DebugDumpProtocol", &Queue<Action::ProtocolDiagnostics>, false, false);
            vm.BindNativeMethod(kScript, "DebugDumpPerf", &Queue<Action::PerfDiagnostics>, false, false);
            vm.BindNativeMethod(kScript, "DebugBindCompanion", &DebugBindCompanion, false, false);
            vm.BindNativeMethod(kScript, "DebugRequestCompanionState", &DebugRequestCompanionState, false, false);
            vm.BindNativeMethod(kScript, "DebugReleaseCompanion", &DebugReleaseCompanion, false, false);
            vm.BindNativeMethod(kScript, "DebugDumpCompanion", &Queue<Action::CompanionDiagnostics>, false, false);
            vm.BindNativeMethod(kScript, "ReportFollowers", &ReportFollowers, false, false);
            vm.BindNativeMethod(kScript, "IsFollowerWatchCurrent", &IsFollowerWatchCurrent, false, false);
            vm.BindNativeMethod(kScript, "ReportFollowerWatch", &ReportFollowerWatch, false, false);
            REX::DEBUG("[Papyrus] registered natives on script '{}'", kScript);
        }
    }

    bool InstallBindHook()
    {
        auto& hook = BindHookSlot();
        if (hook) return hook->GetEnabled();
        hook.emplace("[Papyrus] BindEverythingToScript", RE::ID::GameVM::Ctor, kBindCallOffset, &BindEverythingToScript);
        if (!hook->Init() || !hook->Enable()) {
            hook.reset();
            REX::ERROR("[Papyrus] could not install GameVM bind hook; '{}' natives will not be bound", kScript);
            return false;
        }
        REX::DEBUG("[Papyrus] installed GameVM::Ctor bind hook");
        return true;
    }

    void InstallHelmetConditionHook()
    {
        auto& hook = ConditionHookSlot();
        if (hook) return;
        try {
            if (ConditionSite::Verified()) {
                hook.emplace("[Papyrus] ConditionForm.IsTrue", kConditionIsTrue, kEvaluateCall, &EvaluatePapyrusCondition);
                if (hook->GetType() == REL::EHookType::CALL5 && hook->Init() && hook->Enable()) {
                    REX::INFO("[Papyrus] installed player helmet visibility for ConditionForm.IsTrue");
                    return;
                }
            }
        } catch (...) {
            if (hook && hook->GetEnabled()) hook->Disable();
        }
        hook.reset();
        REX::WARN("[Papyrus] ConditionForm.IsTrue hook unavailable, helmet queries keep their original result");
    }
}
