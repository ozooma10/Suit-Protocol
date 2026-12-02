#include "Integration/DepartureAccess.h"
#include "Util/VerifiedNative.h"

namespace SuitProtocol::DepartureAccess
{
    namespace
    {
        // 1.16.244. ObjectReference.IsLocked (callback 0x1420763B0) returns
        // GetLock(ref)->flags & 1. GetLock (64290) reads ExtraLock and then
        // falls back to a shared lock, so it is called rather than copied.
        using GetLock_t = RE::REFR_LOCK* (*)(RE::TESObjectREFR*);
        // ObjectReference.HasDirectLOS (118345) forwards to this worker:
        // (source, source node, target, target node, out evaluated). Empty node
        // names use the reference positions. It returns false without a ray
        // when either reference is null or the source has no parent cell.
        using HasDirectLOS_t = bool (*)(RE::TESObjectREFR*, const RE::BSFixedString*, RE::TESObjectREFR*,
            const RE::BSFixedString*, bool*);
        // ObjectReference.IsDoorInaccessible (118516): a door base object and
        // form flag 0x100 on the reference.
        constexpr std::uint32_t kInaccessibleDoorFlag = 0x100;

        const REL::Relocation<GetLock_t>& GetLock()
        {
            static const REL::Relocation<GetLock_t> function{ REL::ID(64290) };
            return function;
        }

        const REL::Relocation<HasDirectLOS_t>& HasDirectLOS()
        {
            static const REL::Relocation<HasDirectLOS_t> function{ REL::ID(116267) };
            return function;
        }

        bool Verified()
        {
            static const bool verified =
                Util::VerifiedNative("reference lock lookup", GetLock().address(), 0xBA0610,
                    { 0x40, 0x53, 0x55, 0x56, 0x57, 0x41, 0x56, 0x41, 0x57, 0x48, 0x83, 0xEC, 0x38, 0x48, 0x8B, 0xD9, 0xB2, 0x28 }) &&
                Util::VerifiedNative("direct line-of-sight check", HasDirectLOS().address(), 0x1FA7140,
                    { 0x48, 0x8B, 0xC4, 0x48, 0x89, 0x58, 0x10, 0x48, 0x89, 0x70, 0x18, 0x48, 0x89, 0x78, 0x20, 0x55, 0x41, 0x56, 0x41, 0x57 });
            if (!verified) {
                static bool logged{};
                if (!std::exchange(logged, true)) REX::WARN("[DepartureAccess] native door check unavailable; Papyrus remains in use");
            }
            return verified;
        }
    }

    std::optional<bool> Accessible(std::uint32_t cell, std::uint32_t door)
    {
        if (!Verified()) return std::nullopt;
        auto* exit = RE::TESForm::LookupByID<RE::TESObjectREFR>(door);
        if (!exit || exit->IsDeleted() || exit->IsDisabled()) return false;
        const auto* lock = GetLock()(exit);
        if (lock && lock->IsLocked()) return false;
        const auto base = exit->GetBaseObject();
        if (base && base->Is(RE::FormType::kDOOR) && (exit->GetFormFlags().underlying() & kInaccessibleDoorFlag)) return false;

        auto* player = RE::PlayerCharacter::GetSingleton();
        auto* source = exit->parentCell;
        if (!player || !source || source->formID != cell || player->parentCell != source) return false;
        // Door origins can sit inside the threshold or floor. The authored
        // interaction node keeps the ray on the door face, as in the script.
        static const RE::BSFixedString head{ "C_Head" }, lookAt{ "LookAtNode" };
        bool evaluated{};
        return HasDirectLOS()(player, &head, exit, &lookAt, &evaluated);
    }
}
