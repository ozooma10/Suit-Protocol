#include "Core/SettingsBridge.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>

namespace SuitProtocol
{
    namespace
    {
        using Json = nlohmann::json;

        bool ReadBool(const Json& value, bool& setting)
        {
            if (!value.is_boolean()) return false;
            setting = value.get<bool>();
            return true;
        }

        template <class T>
        bool ReadEnum(const Json& value, T& setting, std::optional<T> (*parse)(std::string_view) noexcept)
        {
            const auto parsed = value.is_string() ? parse(value.get_ref<const std::string&>()) : std::nullopt;
            if (!parsed) return false;
            setting = *parsed;
            return true;
        }

        struct Setting
        {
            std::string_view key;
            bool (*apply)(const Json&, LiveSettings&);
        };

        const std::array kSettings{
            Setting{ "companion.enabled", [](const Json& value, LiveSettings& settings) { return ReadBool(value, settings.companionEnabled); } },
            Setting{ "mode", [](const Json& value, LiveSettings& settings) { return ReadEnum(value, settings.mode, ParseBehaviorMode); } },
            Setting{ "behavior.rejectUnsafeUnseal", [](const Json& value, LiveSettings& settings) { return ReadBool(value, settings.protocol.rejectUnsafeUnseal); } },
            Setting{ "behavior.departureAnticipation", [](const Json& value, LiveSettings& settings) { return ReadBool(value, settings.departureAnticipation); } },
            Setting{ "animation.automatic", [](const Json& value, LiveSettings& settings) { return ReadEnum(value, settings.automaticStyle, ParseAnimationStyle); } },
            Setting{ "animation.hotkey", [](const Json& value, LiveSettings& settings) { return ReadEnum(value, settings.manualStyle, ParseAnimationStyle); } },
            Setting{ "proxy.enabled", [](const Json& value, LiveSettings& settings) { return ReadBool(value, settings.helmetProxyEnabled); } }
        };

        // OSF also delivers hotkey values; their bindings are handled separately.
        constexpr std::array<std::string_view, 2> kHotkeyKeys{ "hotkeys.toggle", "hotkeys.holdHelmet" };
    }

    std::optional<AnimationStyle> ParseAnimationStyle(std::string_view value) noexcept
    {
        if (value == "instant") return AnimationStyle::Instant;
        if (value == "animated") return AnimationStyle::Adaptive;
        return std::nullopt;
    }

    std::optional<BehaviorMode> ParseBehaviorMode(std::string_view value) noexcept
    {
        if (value == "manual") return BehaviorMode::Manual;
        if (value == "automatic") return BehaviorMode::Automatic;
        return std::nullopt;
    }

    SettingApply ApplySetting(std::string_view key, const nlohmann::json& value, LiveSettings& settings) noexcept
    {
        if (std::ranges::contains(kHotkeyKeys, key)) return SettingApply::Ignored;
        const auto setting = std::ranges::find(kSettings, key, &Setting::key);
        if (setting == kSettings.end()) return SettingApply::UnknownKey;
        return setting->apply(value, settings) ? SettingApply::Applied : SettingApply::BadValue;
    }
}
