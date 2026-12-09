#pragma once

#include "Core/LiveSettings.h"

#include <nlohmann/json_fwd.hpp>

#include <cstdint>
#include <optional>
#include <string_view>

namespace SuitProtocol
{
    enum class SettingApply : std::uint8_t
    {
        Applied,
        Ignored,
        UnknownKey,
        BadValue
    };

    std::optional<BehaviorMode> ParseBehaviorMode(std::string_view value) noexcept;
    std::optional<StowDisplayMode> ParseStowDisplayMode(std::string_view value) noexcept;

    // Applies a current OSF Settings value; hotkey bindings are handled separately.
    SettingApply ApplySetting(std::string_view key, const nlohmann::json& value, LiveSettings& settings) noexcept;
}
