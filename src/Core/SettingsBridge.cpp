#include "Core/SettingsBridge.h"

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
        bool ReadNumber(const Json& value, T& setting, double minimum, double maximum)
        {
            if (!value.is_number()) return false;
            const auto number = value.get<double>();
            if (!std::isfinite(number) || number < minimum || number > maximum) return false;
            setting = static_cast<T>(number);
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
            Setting{ "behavior.combatUnsealHoldSeconds", [](const Json& value, LiveSettings& settings) { return ReadNumber(value, settings.combatUnsealHoldSeconds, 0.0, 15.0); } },
            Setting{ "behavior.deferralTimeoutSeconds", [](const Json& value, LiveSettings& settings) { return ReadNumber(value, settings.protocol.deferralTimeoutSeconds, 1.0, 30.0); } },
            Setting{ "behavior.safeDwellSeconds", [](const Json& value, LiveSettings& settings) { return ReadNumber(value, settings.protocol.safeDwellSeconds, 0.0, 15.0); } },
            Setting{ "behavior.transitionCooldownSeconds", [](const Json& value, LiveSettings& settings) { return ReadNumber(value, settings.protocol.transitionCooldownSeconds, 0.0, 5.0); } },
            Setting{ "behavior.commitmentSeconds", [](const Json& value, LiveSettings& settings) { return ReadNumber(value, settings.protocol.commitmentSeconds, 0.0, 10.0); } },
            Setting{ "behavior.rejectUnsafeUnseal", [](const Json& value, LiveSettings& settings) { return ReadBool(value, settings.protocol.rejectUnsafeUnseal); } },
            Setting{ "behavior.departureAnticipation", [](const Json& value, LiveSettings& settings) { return ReadBool(value, settings.departureAnticipation); } },
            Setting{ "animation.automaticStyle", [](const Json& value, LiveSettings& settings) { return ReadEnum(value, settings.automaticStyle, ParseAnimationStyle); } },
            Setting{ "animation.manualStyle", [](const Json& value, LiveSettings& settings) { return ReadEnum(value, settings.manualStyle, ParseAnimationStyle); } },
            Setting{ "proxy.enabled", [](const Json& value, LiveSettings& settings) { return ReadBool(value, settings.helmetProxyEnabled); } }
        };

        // Replayed values for retired controls are not errors. Playback speeds and
        // Smart mode's own seal/unseal rules are gone; hotkeys arrive as settings too.
        constexpr std::array<std::string_view, 7> kIgnoredKeys{ "hotkeys.toggle", "hotkeys.holdHelmet", "animation.fullSpeed",
            "animation.quickSpeed", "behavior.autoUnsealWhenSafe", "behavior.tacticalSealInCombat", "behavior.shipExitAnticipation" };

        constexpr std::array<std::string_view, 16> kRetiredFileKeys{ "mode", "behavior.autoUnsealWhenSafe", "behavior.safeDwellSeconds",
            "behavior.transitionCooldownSeconds", "behavior.rejectUnsafeUnseal", "animation.automaticStyle", "animation.manualStyle",
            "animation.fullSpeed", "animation.quickSpeed", "proxy.enabled",
            "integration.sealScene", "integration.unsealScene", "integration.sealFromHoldScene",
            "integration.unsealHoldScene", "integration.helmetHoldScene", "integration.hideHelmetActorValue" };
    }

    std::optional<AnimationStyle> ParseAnimationStyle(std::string_view value) noexcept
    {
        if (value == "full") return AnimationStyle::Full;
        if (value == "quick") return AnimationStyle::Quick;
        if (value == "instant") return AnimationStyle::Instant;
        if (value == "adaptive") return AnimationStyle::Adaptive;
        return std::nullopt;
    }

    std::optional<BehaviorMode> ParseBehaviorMode(std::string_view value) noexcept
    {
        if (value == "manual") return BehaviorMode::Manual;
        // The former Smart mode's id; Automatic inherits it so a saved selection carries over.
        if (value == "follow_game") return BehaviorMode::Automatic;
        return std::nullopt;
    }

    SettingApply ApplySetting(std::string_view key, const nlohmann::json& value, LiveSettings& settings) noexcept
    {
        if (std::ranges::contains(kIgnoredKeys, key)) return SettingApply::Ignored;
        const auto setting = std::ranges::find(kSettings, key, &Setting::key);
        if (setting == kSettings.end()) return SettingApply::UnknownKey;
        return setting->apply(value, settings) ? SettingApply::Applied : SettingApply::BadValue;
    }

    std::span<const std::string_view> RetiredSettingKeys()
    {
        return kRetiredFileKeys;
    }

    std::vector<std::string> FindRetiredSettingKeys(const nlohmann::json& root)
    {
        std::vector<std::string> found;
        for (const auto key : kRetiredFileKeys) {
            std::string path{ '/' };
            path.append(key);
            std::ranges::replace(path, '.', '/');
            const Json::json_pointer pointer{ path };
            if (root.contains(pointer) && !root.at(pointer).is_null()) found.emplace_back(key);
        }
        return found;
    }
}
