#include "Core/SettingsBridge.h"
#include "Core/HipFits.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cmath>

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

        template <std::size_t Axis>
        bool ReadHipOffset(const Json& value, LiveSettings& settings)
        {
            if (!value.is_number()) return false;
            const auto cm = value.get<double>();
            if (!std::isfinite(cm) || std::abs(cm) > kHipFitLimitMm / 10.0) return false;
            settings.hipOffsetCm[Axis] = static_cast<float>(cm);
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
            Setting{ "proxy.mode", [](const Json& value, LiveSettings& settings) { return ReadEnum(value, settings.stowDisplay, ParseStowDisplayMode); } },
            Setting{ "picker.showUnowned", [](const Json& value, LiveSettings& settings) { return ReadBool(value, settings.showUnownedHelmets); } },
            Setting{ "proxy.rightCm", ReadHipOffset<0> },
            Setting{ "proxy.forwardCm", ReadHipOffset<1> },
            Setting{ "proxy.upCm", ReadHipOffset<2> }
        };

        // OSF also delivers hotkey values; their bindings are handled separately.
        constexpr std::array<std::string_view, 2> kHotkeyKeys{ "hotkeys.toggle", "hotkeys.holdHelmet" };
    }

    std::optional<BehaviorMode> ParseBehaviorMode(std::string_view value) noexcept
    {
        if (value == "manual") return BehaviorMode::Manual;
        if (value == "automatic") return BehaviorMode::Automatic;
        return std::nullopt;
    }

    std::optional<StowDisplayMode> ParseStowDisplayMode(std::string_view value) noexcept
    {
        if (value == "clipped") return StowDisplayMode::Clipped;
        if (value == "tucked") return StowDisplayMode::Tucked;
        if (value == "hidden") return StowDisplayMode::Hidden;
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
