#pragma once

#include <filesystem>
#include <string_view>

namespace SuitProtocol::PluginPaths
{
    // The plugin's loose files, relative to the game's Data folder.
    inline constexpr std::string_view kFolder{ "SFSE/Plugins/SuitProtocol" };

    // Starfield runs with its install folder as the working directory.
    inline std::filesystem::path Data() { return std::filesystem::path{ "Data" } / kFolder; }
    inline std::filesystem::path HelmetProfiles() { return Data() / "profiles.json"; }
    inline std::filesystem::path HelmetFits() { return Data() / "HelmetFits"; }
    inline std::filesystem::path HelmetGrips() { return Data() / "HelmetGrips"; }
}
