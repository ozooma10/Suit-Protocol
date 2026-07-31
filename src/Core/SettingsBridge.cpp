#include "Core/SettingsBridge.h"

#include <nlohmann/json.hpp>

#include <algorithm>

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

		[[nodiscard]] bool IsSettingKey(std::string_view a_key)
		{
			const auto& keys = RetiredSettingKeys();
			return a_key == "behavior.shipExitAnticipation" ||
			       a_key == "behavior.tacticalSealInCombat" ||
			       a_key == "behavior.combatUnsealHoldSeconds" ||
			       std::find(keys.begin(), keys.end(), a_key) != keys.end();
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
		UISettingApply ApplyNumber(const nlohmann::json& a_value, T& a_setting)
		{
			if (!a_value.is_number()) {
				return UISettingApply::kBadValue;
			}
			a_setting = static_cast<T>(a_value.get<double>());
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
		if (!IsSettingKey(a_key)) {
			return UISettingApply::kUnknownKey;
		}

		const auto value = nlohmann::json::parse(a_valueJson, nullptr, false);
		if (value.is_discarded()) {
			return UISettingApply::kBadValue;
		}

		if (a_key == "mode") {
			return ApplyEnum(value, a_settings.mode, ParseBehaviorMode);
		}
		if (a_key == "behavior.autoUnsealWhenSafe") {
			return ApplyBool(value, a_settings.autoUnsealWhenSafe);
		}
		if (a_key == "behavior.shipExitAnticipation") {
			return ApplyBool(value, a_settings.shipExitAnticipationEnabled);
		}
		if (a_key == "behavior.tacticalSealInCombat") {
			return ApplyBool(value, a_settings.tacticalSealInCombat);
		}
		if (a_key == "behavior.combatUnsealHoldSeconds") {
			return ApplyNumber(value, a_settings.combatUnsealHoldSeconds);
		}
		if (a_key == "behavior.safeDwellSeconds") {
			return ApplyNumber(value, a_settings.protocol.safeDwellSeconds);
		}
		if (a_key == "behavior.transitionCooldownSeconds") {
			return ApplyNumber(value, a_settings.protocol.transitionCooldownSeconds);
		}
		if (a_key == "behavior.rejectUnsafeUnseal") {
			return ApplyBool(value, a_settings.protocol.rejectUnsafeUnseal);
		}
		if (a_key == "animation.automaticStyle") {
			return ApplyEnum(value, a_settings.automaticStyle, ParseAnimationStyle);
		}
		if (a_key == "animation.manualStyle") {
			return ApplyEnum(value, a_settings.manualStyle, ParseAnimationStyle);
		}

		if (a_key == "proxy.enabled") {
			return ApplyBool(value, a_settings.helmetProxyEnabled);
		}
		return UISettingApply::kUnknownKey;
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
