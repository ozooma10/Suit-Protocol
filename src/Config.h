#pragma once

#include "Core/LiveSettings.h"

#include <filesystem>
#include <string>

namespace SuitProtocol
{
    // Load-time settings.json values; LiveSettings come from OSF Settings.
    struct Settings : LiveSettings
    {
        std::string helmetProfilesFile{ "Data/SFSE/Plugins/SuitProtocol/profiles.json" };
        bool helmetProfilesHotReload{};
        std::string hideHelmetActorValue{ "ActorShouldHideSpacesuitHelmetCosmeticBreathable_AV" };
        std::string sealScene{ "suitprotocol.route.helmet.stowed_to_head" };
        std::string unsealScene{ "suitprotocol.route.helmet.head_to_stowed" };
        std::string sealFromHoldScene{ "suitprotocol.route.helmet.held_to_head" };
        std::string unsealHoldScene{ "suitprotocol.route.helmet.head_to_held" };
        std::string helmetHoldScene{ "suitprotocol.route.helmet.hold" };
    };

    Settings LoadSettings(const std::filesystem::path& path);
}
