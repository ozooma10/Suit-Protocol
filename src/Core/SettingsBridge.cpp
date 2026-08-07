#include "Core/SettingsBridge.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cmath>

namespace SuitProtocol
{
	namespace
	{
		[[nodiscard]] bool HasDottedKey(
			const nlohmann::json& a_root, std::string_view a_key)
		{
			std::string path{ '/' };
			path.append(a_key);
			std::replace(path.begin(), path.end(), '.', '/');
			const nlohmann::json::json_pointer pointer{ path };
			return a_root.contains(pointer) && !a_root.at(pointer).is_null();
		}

		UISettingApply ApplyBool(const nlohmann::json& a_value, bool& a_setting)
		{
			if (!a_value.is_boolean()) {
				return UISettingApply::kBadValue;
			}
			a_setting = a_value.get<bool>();
			return UISettingApply::kApplied;
		}

		template <class T>
		UISettingApply ApplyNumber(
			const nlohmann::json& a_value, T& a_setting,
			double a_minimum, double a_maximum)
		{
			if (!a_value.is_number()) {
				return UISettingApply::kBadValue;
			}
			const auto parsed = a_value.get<double>();
			if (!std::isfinite(parsed) || parsed < a_minimum || parsed > a_maximum) {
				return UISettingApply::kBadValue;
			}
			a_setting = static_cast<T>(parsed);
			return UISettingApply::kApplied;
		}

		template <class T>
		UISettingApply ApplyEnum(
			const nlohmann::json& a_value,
			T& a_setting,
			std::optional<T> (*a_parse)(std::string_view) noexcept)
		{
			if (!a_value.is_string()) {
				return UISettingApply::kBadValue;
			}
			const auto parsed = a_parse(a_value.get_ref<const std::string&>());
			if (!parsed) {
				return UISettingApply::kBadValue;
			}
			a_setting = *parsed;
			return UISettingApply::kApplied;
		}

		using ApplySetting = UISettingApply (*)(
			const nlohmann::json&, LiveSettings&);
		struct SettingDescriptor
		{
			std::string_view key;
			ApplySetting apply;
		};

		const std::array<SettingDescriptor, 11> kSettingDescriptors{
			SettingDescriptor{ "mode", +[](const nlohmann::json& value, LiveSettings& settings) {
				return ApplyEnum(value, settings.mode, ParseBehaviorMode);
			} },
			SettingDescriptor{ "behavior.autoUnsealWhenSafe", +[](const nlohmann::json& value, LiveSettings& settings) {
				return ApplyBool(value, settings.autoUnsealWhenSafe);
			} },
			SettingDescriptor{ "behavior.shipExitAnticipation", +[](const nlohmann::json& value, LiveSettings& settings) {
				return ApplyBool(value, settings.shipExitAnticipationEnabled);
			} },
			SettingDescriptor{ "behavior.tacticalSealInCombat", +[](const nlohmann::json& value, LiveSettings& settings) {
				return ApplyBool(value, settings.tacticalSealInCombat);
			} },
			SettingDescriptor{ "behavior.combatUnsealHoldSeconds", +[](const nlohmann::json& value, LiveSettings& settings) {
				return ApplyNumber(value, settings.combatUnsealHoldSeconds, 0.0, 15.0);
			} },
			SettingDescriptor{ "behavior.safeDwellSeconds", +[](const nlohmann::json& value, LiveSettings& settings) {
				return ApplyNumber(value, settings.protocol.safeDwellSeconds, 0.0, 15.0);
			} },
			SettingDescriptor{ "behavior.transitionCooldownSeconds", +[](const nlohmann::json& value, LiveSettings& settings) {
				return ApplyNumber(value, settings.protocol.transitionCooldownSeconds, 0.0, 5.0);
			} },
			SettingDescriptor{ "behavior.rejectUnsafeUnseal", +[](const nlohmann::json& value, LiveSettings& settings) {
				return ApplyBool(value, settings.protocol.rejectUnsafeUnseal);
			} },
			SettingDescriptor{ "animation.automaticStyle", +[](const nlohmann::json& value, LiveSettings& settings) {
				return ApplyEnum(value, settings.automaticStyle, ParseAnimationStyle);
			} },
			SettingDescriptor{ "animation.manualStyle", +[](const nlohmann::json& value, LiveSettings& settings) {
				return ApplyEnum(value, settings.manualStyle, ParseAnimationStyle);
			} },
			SettingDescriptor{ "proxy.enabled", +[](const nlohmann::json& value, LiveSettings& settings) {
				return ApplyBool(value, settings.helmetProxyEnabled);
			} }
		};

		[[nodiscard]] const SettingDescriptor* FindSetting(std::string_view a_key)
		{
			const auto it = std::find_if(
				kSettingDescriptors.begin(), kSettingDescriptors.end(),
				[a_key](const auto& descriptor) { return descriptor.key == a_key; });
			return it == kSettingDescriptors.end() ? nullptr : &*it;
		}
	}

	std::optional<AnimationStyle> ParseAnimationStyle(std::string_view a_value) noexcept
	{
		if (a_value == "full") {
			return AnimationStyle::kFull;
		}
		if (a_value == "quick") {
			return AnimationStyle::kQuick;
		}
		if (a_value == "instant") {
			return AnimationStyle::kInstant;
		}
		if (a_value == "adaptive") {
			return AnimationStyle::kAdaptive;
		}
		return std::nullopt;
	}

	std::optional<BehaviorMode> ParseBehaviorMode(std::string_view a_value) noexcept
	{
		if (a_value == "manual") {
			return BehaviorMode::kManual;
		}
		if (a_value == "follow_game") {
			return BehaviorMode::kFollowGame;
		}
		return std::nullopt;
	}

	UISettingApply ApplyUISetting(
		std::string_view a_key,
		std::string_view a_valueJson,
		LiveSettings& a_settings) noexcept
	{
		if (a_key == "hotkeys.toggle" ||
			a_key == "hotkeys.holdHelmet" ||
			a_key == "animation.fullSpeed" ||
			a_key == "animation.quickSpeed") {
			// Playback speed controls were retired. Ignore any stale OSF UI replay
			// so old persisted values can never override normal 1.0x playback.
			return UISettingApply::kIgnored;
		}
		const auto* descriptor = FindSetting(a_key);
		if (!descriptor) {
			return UISettingApply::kUnknownKey;
		}

		const auto value = nlohmann::json::parse(a_valueJson, nullptr, false);
		if (value.is_discarded()) {
			return UISettingApply::kBadValue;
		}

		try {
			return descriptor->apply(value, a_settings);
		} catch (...) {
			return UISettingApply::kBadValue;
		}
	}

	const std::vector<std::string>& RetiredSettingKeys()
	{
		static const std::vector<std::string> keys{
			"mode",
			"behavior.autoUnsealWhenSafe",
			"behavior.safeDwellSeconds",
			"behavior.transitionCooldownSeconds",
			"behavior.rejectUnsafeUnseal",
			"animation.automaticStyle",
			"animation.manualStyle",
			"animation.fullSpeed",
			"animation.quickSpeed",
			"proxy.enabled"
		};
		return keys;
	}

	std::vector<std::string> FindRetiredSettingKeys(const nlohmann::json& a_root)
	{
		std::vector<std::string> found;
		for (const auto& key : RetiredSettingKeys()) {
			if (HasDottedKey(a_root, key)) {
				found.push_back(key);
			}
		}
		return found;
	}
}
