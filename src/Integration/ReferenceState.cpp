#include "Integration/ReferenceState.h"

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
