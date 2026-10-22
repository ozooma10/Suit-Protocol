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
        std::string helmetFitsDirectory{ "Data/SFSE/Plugins/SuitProtocol/HelmetFits" };
    };

    Settings LoadSettings(const std::filesystem::path& path);
}
