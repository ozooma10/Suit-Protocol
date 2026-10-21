#include "Integration/CockpitExit.h"

namespace SuitProtocol::CockpitExit
{
    namespace
    {
        bool Matches(std::uintptr_t address, std::initializer_list<unsigned char> bytes)
        {
            return std::memcmp(reinterpret_cast<const void*>(address), bytes.begin(), bytes.size()) == 0;
        }
    }

    RE::BSTEventSource<RE::TakeoffMenu_ExitShip>* Source()
    {
        using Getter = RE::BSTEventSource<RE::TakeoffMenu_ExitShip>* (*)();
        static const REL::Relocation<Getter> getter{ RE::ID::TakeoffMenu_ExitShip::GetEventSource };
        // Unique address-library mapping and factory/consumer edges verified.
        if (getter.address() != REL::Offset(0x1678CF0).address() ||
            !Matches(getter.address(), {0x48, 0x83, 0xEC, 0x28, 0x65, 0x48, 0x8B, 0x04})) return nullptr;
        auto* source = getter();
        return reinterpret_cast<std::uintptr_t>(source) == REL::Offset(0x6221718).address() &&
            *reinterpret_cast<const std::uintptr_t*>(source) == REL::Offset(0x4C919C0).address() ? source : nullptr;
    }

    RE::NiPointer<RE::TESObjectREFR> Destination(RE::TESObjectREFR* ship)
    {
        using Landed = bool (*)(RE::TESObjectREFR*);
        using Marker = void (*)(RE::TESObjectREFR*, RE::NiPointer<RE::TESObjectREFR>*);
        static const REL::Relocation<Landed> landed{ REL::ID(119909) };
        static const REL::Relocation<Marker> marker{ REL::ID(119957) };
        RE::NiPointer<RE::TESObjectREFR> result;
        // Same landed predicate and destination selector as TakeoffMenu's
        // travel worker. No generic home-planet or fallback-marker inference.
        if (!ship || landed.address() != REL::Offset(0x2119F60).address() ||
            marker.address() != REL::Offset(0x2121570).address() ||
            !Matches(landed.address(), {0x40, 0x57, 0x48, 0x83, 0xEC, 0x20, 0x48, 0x8B}) ||
            !Matches(marker.address(), {0x40, 0x55, 0x53, 0x57, 0x48, 0x8B, 0xEC, 0x48}) || !landed(ship)) return result;
        marker(ship, &result);
        return result;
    }

#ifdef SUIT_PROTOCOL_TEST_HOOKS
    void TestAction(int action)
    {
        auto* player = RE::PlayerCharacter::GetSingleton();
        if (!player || !player->parentCell) return;
        if (action == 0) {
            player->parentCell->ForEachReference([](const RE::NiPointer<RE::TESObjectREFR>& ref) {
                const auto base = ref->GetBaseObject();
                if (base && base->Is(RE::FormType::kFURN)) REX::INFO("[CockpitTest] furniture={:08X} base={:08X} '{}' pos={},{},{}",
                    ref->formID, base->formID, base->GetFormEditorID(), ref->data.location.x, ref->data.location.y, ref->data.location.z);
                if (base && base->Is(RE::FormType::kDOOR)) REX::INFO("[ShipTest] door={:08X} base={:08X} '{}' pos={},{},{}",
                    ref->formID, base->formID, base->GetFormEditorID(), ref->data.location.x, ref->data.location.y, ref->data.location.z);
                return RE::BSContainer::ForEachResult::kContinue;
            });
        } else if (action == 1 && RE::UI::GetSingleton()->IsMenuOpen("TakeoffMenu")) {
            if (auto* source = Source()) {
                REX::INFO("[CockpitTest] dispatching ExitShip through native event source");
                source->Notify(RE::TakeoffMenu_ExitShip{});
            }
        } else if (action == 2 && RE::UI::GetSingleton()->IsMenuOpen("TakeoffMenu")) {
            // TakeoffMenu_CloseMenu (Get Up): separate source and consumer,
            // RVA 16758B0 hides the menu and requests the chair exit.
            struct CloseMenu {};
            using Getter = RE::BSTEventSource<CloseMenu>* (*)();
            const REL::Relocation<Getter> getter{ REL::ID(93872) };
            if (getter.address() != REL::Offset(0x1678C50).address()) return;
            auto* source = getter();
            if (reinterpret_cast<std::uintptr_t>(source) != REL::Offset(0x62216E8).address() ||
                *reinterpret_cast<std::uintptr_t*>(source) != REL::Offset(0x4C919B0).address()) return;
            REX::INFO("[CockpitTest] dispatching Get Up through native CloseMenu source");
            source->Notify(CloseMenu{});
        }
    }
#endif
}
