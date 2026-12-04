#include "Integration/FollowerRoster.h"
#include "Util/SceneGraphRead.h"
#include "Util/VerifiedNative.h"

#include <array>
#include <cstring>
#include <vector>

namespace SuitProtocol::FollowerRoster
{
    namespace
    {
        namespace Read = OSF::RE::GraphRead;

        // Starfield.esm forms read by SQ_FollowersScript / SQ_CompanionsScript
        // (VMAD properties of the two quests, dumped from the master file).
        constexpr std::uint32_t kFollowersQuest = 0x0000D773;   // SQ_Followers
        constexpr std::uint32_t kActiveFollowersAlias = 17;     // ActiveFollowers (collection)
        constexpr std::uint32_t kCompanionsQuest = 0x002A567C;  // SQ_Companions
        constexpr std::uint32_t kActiveCompanionAlias = 0;      // ActiveCompanion (one reference)
        constexpr std::uint32_t kFollowerStateValue = 0x00000344;
        constexpr std::uint32_t kFollowGlobal = 0x0000D839;     // iFollower_Com_Follow (1)
        constexpr std::uint32_t kWaitGlobal = 0x0000D83A;       // iFollower_Com_Wait (2)

        // 1.16.244 quest alias storage, from ReferenceAlias.GetReference
        // (ID 117202) and RefCollectionAlias.GetCount/GetAt (117218, helper
        // 68456). Under the read lock at quest+E0, FindAliasIndex (68420) maps an
        // alias ID to a slot. The slot indexes both the alias definitions at
        // quest+90 (alias+10 owning quest, alias+20 ID) and the fill table at
        // quest+D8: 0x18-byte entries {u32 count; ...; i32 capacity@8;
        // handles@10}, inline when capacity is negative, else a pointer.
        // Each handle is a 4-byte ObjectRefHandle.
        constexpr std::uintptr_t kQuestAliases = 0x90;
        constexpr std::uintptr_t kQuestFills = 0xD8;
        constexpr std::uintptr_t kQuestLock = 0xE0;
        constexpr std::uintptr_t kAliasOwner = 0x10;
        constexpr std::uintptr_t kAliasID = 0x20;
        constexpr std::uintptr_t kFillStride = 0x18;
        constexpr std::uintptr_t kFillCapacity = 0x8;
        constexpr std::uintptr_t kFillHandles = 0x10;
        constexpr std::uint32_t kMaxHandles = 64;
        constexpr std::uint32_t kNoSlot = 0xFFFFFFFF;

        using FindAliasIndex_t = std::uint32_t (*)(RE::TESQuest*, std::uint32_t);

        bool FindAliasIndexVerified()
        {
            static const REL::Relocation<FindAliasIndex_t> function{ REL::ID(68420) };
            static const bool verified = Util::VerifiedNative("quest alias index lookup", function.address(), 0xCF72D0,
                { 0x40, 0x57, 0xBF, 0xFF, 0xFF, 0xFF, 0xFF, 0x44, 0x8B, 0xD2, 0x3B, 0xD7 });
            return verified;
        }

        void Reject(const char* reason)
        {
            // One warning per session: the caller falls back to Papyrus.
            static bool logged{};
            if (!std::exchange(logged, true)) REX::WARN("[FollowerRoster] native roster unavailable: {}", reason);
        }

        // Copies the alias's filled reference handles. Null when the quest does
        // not match the verified layout.
        std::optional<std::vector<std::uint32_t>> AliasHandles(RE::TESQuest* quest, std::uint32_t aliasID)
        {
            static const REL::Relocation<FindAliasIndex_t> findAliasIndex{ REL::ID(68420) };
            const auto base = reinterpret_cast<std::uintptr_t>(quest);
            RE::BSAutoReadLock lock{ *reinterpret_cast<RE::BSReadWriteLock*>(base + kQuestLock) };
            const auto slot = findAliasIndex(quest, aliasID);
            if (slot == kNoSlot) return std::nullopt;

            std::uintptr_t aliases{}, alias{}, owner{}, fills{};
            std::uint32_t id{};
            if (!Read::Pointer(base + kQuestAliases, aliases) || !aliases ||
                !Read::Pointer(aliases + slot * sizeof(void*), alias) || !alias ||
                !Read::U32(alias + kAliasID, id) || id != aliasID ||
                !Read::Pointer(alias + kAliasOwner, owner) || owner != base ||
                !Read::Pointer(base + kQuestFills, fills) || !fills) return std::nullopt;

            const auto entry = fills + slot * kFillStride;
            std::uint32_t count{}, capacity{};
            if (!Read::U32(entry, count) || count > kMaxHandles || !Read::U32(entry + kFillCapacity, capacity)) return std::nullopt;
            std::vector<std::uint32_t> handles;
            if (!count) return handles;
            std::uintptr_t data = entry + kFillHandles;
            if (static_cast<std::int32_t>(capacity) >= 0 && (!Read::Pointer(entry + kFillHandles, data) || !data)) return std::nullopt;
            handles.resize(count);
            for (std::uint32_t i = 0; i < count; ++i) {
                if (!Read::U32(data + i * sizeof(std::uint32_t), handles[i])) return std::nullopt;
            }
            return handles;
        }

        // A disabled reference still fills its alias slots, but the Papyrus
        // reads the adapter used treat it as absent: in game, disabling the
        // following companion made SuitProtocolFollowers report no companion
        // while both aliases still held her. Match that.
        RE::NiPointer<RE::TESObjectREFR> ResolveFollower(std::uint32_t raw)
        {
            if (!raw) return nullptr;
            RE::BSPointerHandle<RE::TESObjectREFR> handle;
            static_assert(sizeof(handle) == sizeof(raw));
            std::memcpy(std::addressof(handle), std::addressof(raw), sizeof(raw));
            auto reference = handle.get();
            if (reference && reference->IsDisabled()) reference.reset();
            return reference;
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

    std::optional<Sample> Read()
    {
        if (!FindAliasIndexVerified()) {
            Reject("FindAliasIndex fingerprint mismatch");
            return std::nullopt;
        }
        auto* followers = RE::TESForm::LookupByID<RE::TESQuest>(kFollowersQuest);
        auto* companions = RE::TESForm::LookupByID<RE::TESQuest>(kCompanionsQuest);
        auto* followerState = RE::TESForm::LookupByID<RE::ActorValueInfo>(kFollowerStateValue);
        const auto* follow = RE::TESForm::LookupByID<RE::TESGlobal>(kFollowGlobal);
        const auto* wait = RE::TESForm::LookupByID<RE::TESGlobal>(kWaitGlobal);
        if (!followers || !companions || !followerState || !follow || !wait) {
            Reject("a follower quest, actor value or global is missing");
            return std::nullopt;
        }

        const auto companion = AliasHandles(companions, kActiveCompanionAlias);
        const auto active = AliasHandles(followers, kActiveFollowersAlias);
        if (!companion || !active) {
            Reject("quest alias layout did not match 1.16.244");
            return std::nullopt;
        }
        // Handles resolve outside the quest lock, as the engine's own natives do.
        if (companion->empty() || !std::ranges::contains(*active, companion->front())) return Sample{};
        const auto reference = ResolveFollower(companion->front());
        auto* actor = reference ? reference->As<RE::Actor>() : nullptr;
        if (!actor) return Sample{};
        // Let the quest's Papyrus poll report a distant follower. The alias
        // can remain filled while their native actor data is being unloaded.
        if (!actor->parentCell || !actor->parentCell->IsAttached()) return std::nullopt;
        const auto companionID = actor->formID;
        const float state = static_cast<RE::ActorValueOwner*>(actor)->GetActorValue(*followerState);
        if (state == follow->GetValue()) return Sample{ companionID, FollowerState::Following };
        if (state == wait->GetValue()) return Sample{ companionID, FollowerState::Waiting };
        return Sample{};
    }
}
