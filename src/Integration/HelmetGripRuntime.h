#pragma once
#include "Core/CarriedAlignment.h"
#include <functional>
namespace RE
{
    class Actor;
    class TESObjectARMO;
} // namespace RE
namespace SuitProtocol::Grip
{
    struct Motion;
    struct FirstPersonGrip
    {
        std::string key;
        std::function<std::shared_ptr<const Motion>()> prepare;
    };
    FirstPersonGrip FirstPersonMotion(RE::Actor* actor, RE::TESObjectARMO* armor, bool removal);
    bool Install();
    bool Select(RE::Actor* actor, RE::TESObjectARMO* armor, bool removal);
    // Game-thread only. Returns a value so reloads cannot invalidate runtime caches.
    std::optional<CarriedAlignment> CarriedFit(RE::Actor* actor, RE::TESObjectARMO* armor);
    std::uint64_t FitRevision(RE::Actor* actor);
    void Clear(unsigned actor);
    void ResetWorld();
} // namespace SuitProtocol::Grip
