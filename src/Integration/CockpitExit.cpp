#include "Integration/CockpitExit.h"
#include "Util/VerifiedNative.h"

namespace SuitProtocol::CockpitExit
{
    RE::BSTEventSource<RE::TakeoffMenu_ExitShip>* Source()
    {
        using Getter = RE::BSTEventSource<RE::TakeoffMenu_ExitShip>* (*)();
        // Bound locally: CommonLibSF checkouts may still leave this ID as 0,
        // which aborts at relocation. Unique address-library mapping and
        // factory/consumer edges verified.
        static const REL::Relocation<Getter> getter{ REL::ID(93873) };
        static const bool supported = Util::VerifiedNative("cockpit exit source getter", getter.address(), 0x1678CF0,
            { 0x48,0x83,0xEC,0x28,0x65,0x48,0x8B,0x04 });
        if (!supported) return nullptr;
        static const REL::Relocation<std::uintptr_t> expectedSource{ REL::ID(948827) };
        static const REL::Relocation<std::uintptr_t> expectedVtable{ REL::ID(445864) };
        auto* source = getter();
        return reinterpret_cast<std::uintptr_t>(source) == expectedSource.address() &&
            Util::IsReadableRange(reinterpret_cast<std::uintptr_t>(source), sizeof(std::uintptr_t)) &&
            *reinterpret_cast<const std::uintptr_t*>(source) == expectedVtable.address() ? source : nullptr;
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
        static const bool supported =
            Util::VerifiedNative("cockpit landed predicate", landed.address(), 0x2119F60,
                { 0x40,0x57,0x48,0x83,0xEC,0x20,0x48,0x8B }) &&
            Util::VerifiedNative("cockpit destination marker", marker.address(), 0x2121570,
                { 0x40,0x55,0x53,0x57,0x48,0x8B,0xEC,0x48 });
        if (!ship || !supported || !landed(ship)) return result;
        marker(ship, &result);
        return result;
    }

}
