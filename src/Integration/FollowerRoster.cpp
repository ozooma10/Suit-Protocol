#include "Integration/FollowerRoster.h"

#include <array>
#include <vector>
#include "Core/Types.h"

namespace SuitProtocol::FollowerRoster
{
    namespace
    {
        // Starfield.esm forms read by SQ_FollowersScript / SQ_CompanionsScript
        // (VMAD properties of the two quests, dumped from the master file).
        constexpr std::uint32_t kFollowersQuest = 0x0000D773;   // SQ_Followers
        constexpr std::uint32_t kActiveFollowersAlias = 17;     // ActiveFollowers (collection)
        constexpr std::uint32_t kFollowerStateValue = 0x00000344;
        constexpr std::uint32_t kFollowGlobal = 0x0000D839;     // iFollower_Com_Follow (1)
        constexpr std::uint32_t kWaitGlobal = 0x0000D83A;       // iFollower_Com_Wait (2)
        constexpr std::uint32_t kNoSlot = 0xFFFFFFFF;

        void Reject(const char* reason)
        {
            // One warning per session: the caller falls back to Papyrus.
            static bool logged{};
            if (!std::exchange(logged, true)) REX::WARN("[FollowerRoster] native roster unavailable: {}", reason);
        }

        // Copies the alias's filled reference handles under the quest's alias
        // lock, as ReferenceAlias.GetReference / RefCollectionAlias.GetAt do.
        // Null when the quest has no such alias.
        std::optional<std::vector<RE::BSPointerHandle<RE::TESObjectREFR>>> AliasHandles(const RE::TESQuest& quest, std::uint32_t aliasID)
        {
            const RE::BSAutoReadLock lock{ quest.aliasLock };
            const auto slot = quest.FindAliasIndex(aliasID);
            if (slot == kNoSlot || !quest.aliasFills) return std::nullopt;
            const auto handles = quest.aliasFills[slot].handles();
            return std::vector(handles.begin(), handles.end());
        }
    }

    bool Subscribe(std::int32_t token)
    {
        auto* game = RE::GameVM::GetSingleton();
        auto* vm = game ? game->GetVM() : nullptr;
        auto* player = RE::PlayerCharacter::GetSingleton();
        if (!vm || !player) return false;
        const auto& handles = vm->GetObjectHandlePolicy();
        const auto handle = handles.GetHandleForObject(static_cast<std::uint32_t>(player->GetFormType()), player);
        if (handle == handles.EmptyHandle()) return false;
        constexpr auto* script = "SuitProtocolFollowerEvents";
        RE::BSTSmartPointer<RE::BSScript::Object> object;
        if (!vm->FindBoundObject(handle, script, false, object, true)) {
            if (!token) return true;
            auto* bindings = RE::BSScript::Internal::VirtualMachine::GetSingleton();
            if (!bindings || !vm->CreateObject(script, object) || !object) return false;
            bindings->BindObject(object, handle, false);
            RE::BSTSmartPointer<RE::BSScript::Object> bound;
            if (!vm->FindBoundObject(handle, script, false, bound, true) || bound.get() != object.get()) return false;
        }
        return vm->DispatchMethodCall(object, "Subscribe", [token](RE::BSScrapArray<RE::BSScript::Variable>& args) {
            args.resize(1);
            RE::BSScript::PackVariable(args[0], token);
            return true;
        }, RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor>(), 0);
    }

    FollowerSnapshot Read(FollowerMembers& confirmed)
    {
        static auto* const followers = RE::TESForm::LookupByID<RE::TESQuest>(kFollowersQuest);
        static auto* const followerState = RE::TESForm::LookupByID<RE::ActorValueInfo>(kFollowerStateValue);
        static const auto* const follow = RE::TESForm::LookupByID<RE::TESGlobal>(kFollowGlobal);
        static const auto* const wait = RE::TESForm::LookupByID<RE::TESGlobal>(kWaitGlobal);
        if (!followers || !followerState || !follow || !wait) {
            Reject("a follower quest, actor value or global is missing");
            return std::nullopt;
        }

        const auto active = AliasHandles(*followers, kActiveFollowersAlias);
        if (!active) {
            Reject("ActiveFollowers alias is missing");
            return std::nullopt;
        }
        // Handles resolve outside the quest lock, as the engine's own natives do.
        bool complete = true;
        for (const auto& handle : *active) {
            const auto reference = handle.get();
            // A nonempty handle can temporarily fail to resolve during travel.
            if (handle && !reference) { complete = false; continue; }
            if (!reference) continue;
            auto* actor = reference->As<RE::Actor>();
            if (!actor || actor->formID == kPlayerFormID) continue;
            if (reference->IsDisabled() || reference->IsDeleted()) {
                confirmed[actor->formID] = FollowerState::None;
                continue;
            }
            // Papyrus can still query the roster when a distant member unloads.
            if (!actor->parentCell || !actor->parentCell->IsAttached()) { complete = false; continue; }
            const auto state = static_cast<RE::ActorValueOwner*>(actor)->GetActorValue(*followerState);
            if (state == follow->GetValue()) confirmed[actor->formID] = FollowerState::Following;
            else if (state == wait->GetValue()) confirmed[actor->formID] = FollowerState::Waiting;
            else confirmed[actor->formID] = FollowerState::None;
        }
        if (!complete) return std::nullopt;
        std::erase_if(confirmed, [](const auto& member) { return member.second == FollowerState::None; });
        return std::exchange(confirmed, {});
    }
}
