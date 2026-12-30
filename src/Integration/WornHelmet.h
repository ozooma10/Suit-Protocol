#pragma once

#include "Core/RuntimeHelmetFit.h"

namespace SuitProtocol
{
    // Own the selection, never a reference to worn actor geometry.
    struct WornHelmet
    {
        std::string path;
        std::vector<Grip::HeadPiece> pieces;
        std::uint32_t addonID;
    };

    namespace Grip
    {
        void EnableWornHelmets();
        std::optional<WornHelmet> SelectWornHelmet(const RE::TESObjectARMO& armor, bool female,
            std::span<const std::string> wornPaths);
    }

    RE::NiPointer<RE::NiAVObject> CreateWornHelmet(const WornHelmet& helmet);
    bool ReplaceHelmetVisual(RE::NiAVObject& sceneProp, RE::NiAVObject& shell);
    void SetFirstPersonHelmetLayer(RE::NiAVObject& object);
}
