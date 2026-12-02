#include "Integration/ReferenceState.h"
#include "Util/VerifiedNative.h"

namespace SuitProtocol::ReferenceState
{
    namespace
    {
        using GetLock_t = RE::REFR_LOCK* (*)(RE::TESObjectREFR*);
        using GetOpenState_t = std::uint8_t (*)(RE::TESObjectREFR*);
        using GetLinkedRef_t = RE::TESObjectREFR* (*)(RE::ExtraDataList*, RE::BGSKeyword*, bool);
        using IsInTrigger_t = bool (*)(void*, std::uint32_t, RE::TESObjectREFR*, RE::TESObjectREFR*);
        using HasDirectLOS_t = bool (*)(RE::TESObjectREFR*, const RE::BSFixedString*, RE::TESObjectREFR*,
            const RE::BSFixedString*, bool*);
        constexpr std::uint32_t kInaccessibleDoorFlag = 0x100;

        const REL::Relocation<GetLock_t>& GetLock()
        {
            static const REL::Relocation<GetLock_t> function{ REL::ID(64290) };
            return function;
        }
        const REL::Relocation<GetOpenState_t>& OpenState()
        {
            static const REL::Relocation<GetOpenState_t> function{ REL::ID(47134) };
            return function;
        }
        const REL::Relocation<GetLinkedRef_t>& LinkedRef()
        {
            static const REL::Relocation<GetLinkedRef_t> function{ REL::ID(44922) };
            return function;
        }
        const REL::Relocation<IsInTrigger_t>& InTrigger()
        {
            static const REL::Relocation<IsInTrigger_t> function{ REL::ID(118362) };
            return function;
        }
        const REL::Relocation<HasDirectLOS_t>& DirectLOS()
        {
            static const REL::Relocation<HasDirectLOS_t> function{ REL::ID(116267) };
            return function;
        }
    }

    bool Verified()
    {
        static const bool verified = [] {
            const bool lock = Util::VerifiedNative("reference lock lookup", GetLock().address(), 0xBA0610,
                { 0x40, 0x53, 0x55, 0x56, 0x57, 0x41, 0x56, 0x41, 0x57, 0x48, 0x83, 0xEC, 0x38, 0x48, 0x8B, 0xD9, 0xB2, 0x28 });
            const bool open = Util::VerifiedNative("door open state", OpenState().address(), 0x5CDC70,
                { 0x40, 0x53, 0x55, 0x56, 0x57, 0x41, 0x56, 0x48, 0x83, 0xEC, 0x20, 0x4C, 0x8B, 0xF1 });
            const bool linked = Util::VerifiedNative("linked reference lookup", LinkedRef().address(), 0x517D60,
                { 0x44, 0x88, 0x44, 0x24, 0x18, 0x48, 0x89, 0x54, 0x24, 0x10, 0x48, 0x89, 0x4C, 0x24, 0x08, 0x55 });
            const bool trigger = Util::VerifiedNative("trigger occupancy", InTrigger().address(), 0x20762A0,
                { 0x4C, 0x8B, 0xDC, 0x57, 0x48, 0x83, 0xEC, 0x40, 0x49, 0x8B, 0xF9, 0x4D, 0x85, 0xC9, 0x0F, 0x84 });
            const bool los = Util::VerifiedNative("direct line-of-sight check", DirectLOS().address(), 0x1FA7140,
                { 0x48, 0x8B, 0xC4, 0x48, 0x89, 0x58, 0x10, 0x48, 0x89, 0x70, 0x18, 0x48, 0x89, 0x78, 0x20, 0x55, 0x41, 0x56, 0x41, 0x57 });
            return lock && open && linked && trigger && los;
        }();
        return verified;
    }

    bool IsLocked(RE::TESObjectREFR& reference)
    {
        const auto* lock = GetLock()(&reference);
        return lock && lock->IsLocked();
    }

    bool IsDoorInaccessible(RE::TESObjectREFR& reference)
    {
        const auto base = reference.GetBaseObject();
        return base && base->Is(RE::FormType::kDOOR) && (reference.GetFormFlags().underlying() & kInaccessibleDoorFlag);
    }

    std::int32_t GetOpenState(RE::TESObjectREFR& reference)
    {
        return OpenState()(&reference);
    }

    RE::TESObjectREFR* GetLinkedRef(RE::TESObjectREFR& reference, RE::BGSKeyword* keyword)
    {
        auto* extras = reference.extraDataList.get();
        return extras ? LinkedRef()(extras, keyword, true) : nullptr;
    }

    bool IsInTrigger(RE::TESObjectREFR& trigger, RE::TESObjectREFR& reference)
    {
        return InTrigger()(nullptr, 0, &trigger, &reference);
    }

    bool HasDirectLOS(RE::TESObjectREFR& source, const RE::BSFixedString& sourceNode, RE::TESObjectREFR& target,
        const RE::BSFixedString& targetNode)
    {
        bool evaluated{};
        return DirectLOS()(&source, &sourceNode, &target, &targetNode, &evaluated);
    }

    bool Is3DLoaded(RE::TESObjectREFR& reference)
    {
        const auto loaded = reference.loadedData.LockRead();
        return *loaded && (*loaded)->data3D;
    }
}
