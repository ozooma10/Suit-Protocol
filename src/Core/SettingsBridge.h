#pragma once

#include "Core/LiveSettings.h"

#include <nlohmann/json_fwd.hpp>

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace SuitProtocol
{
    enum class SettingApply : std::uint8_t
    {
        Applied,
        Ignored,
        UnknownKey,
        BadValue
    };

    std::optional<AnimationStyle> ParseAnimationStyle(std::string_view value) noexcept;
    std::optional<BehaviorMode> ParseBehaviorMode(std::string_view value) noexcept;

    // Applies one OSF Settings value. A float can arrive integer-shaped; any
    // other JSON type, or a value outside the setting's range, is a bad value.
    SettingApply ApplySetting(std::string_view key, const nlohmann::json& value, LiveSettings& settings) noexcept;

    // settings.json keys that moved to the in-game OSF Settings menu.
    std::span<const std::string_view> RetiredSettingKeys();
    std::vector<std::string> FindRetiredSettingKeys(const nlohmann::json& root);
}
