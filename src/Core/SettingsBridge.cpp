#include "Core/SettingsBridge.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <memory>

namespace SuitProtocol
{
	namespace
	{
		// Splits "proxy.spring.stiffness" and walks the parsed document one
		// segment at a time. Mirrors Config.cpp's Read() presence semantics: a
		// key counts as present only when every parent is an object and the
		// leaf itself exists and is non-null, so the warning never fires on a
		// key the old parser would also have skipped.
		[[nodiscard]] bool HasDottedKey(
			const nlohmann::json& a_root, std::string_view a_key)
		{
			const nlohmann::json* node = std::addressof(a_root);
			std::size_t at = 0;
			while (at <= a_key.size()) {
				const auto dot = a_key.find('.', at);
				const auto segment = a_key.substr(
					at, dot == std::string_view::npos ? std::string_view::npos : dot - at);
				if (!node->is_object()) {
					return false;
				}
				const auto it = node->find(segment);
				if (it == node->end() || it->is_null()) {
					return false;
				}
				if (dot == std::string_view::npos) {
					return true;
				}
				node = std::addressof(*it);
				at = dot + 1;
			}
			return false;
		}
	}

	AnimationStyle ParseAnimationStyle(
		std::string_view a_value, AnimationStyle a_fallback) noexcept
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
		return a_fallback;
	}

	BehaviorMode ParseBehaviorMode(
		std::string_view a_value, BehaviorMode a_fallback) noexcept
	{
		if (a_value == "manual") {
			return BehaviorMode::kManual;
		}
		if (a_value == "follow_game") {
			return BehaviorMode::kFollowGame;
		}
		// Keep-current-value, same as ParseAnimationStyle. Silently resolving an
		// unrecognized string to Follow Game would hand a Manual-mode user back
		// to the game's automatic helmet policy with no diagnostic if a schema
		// revision ever renamed an option or a stale stored value arrived.
		return a_fallback;
	}

	UISettingApply ApplyUISetting(
		std::string_view a_key,
		std::string_view a_valueJson,
		LiveSettings& a_settings) noexcept
	{
		// "hotkeys.toggle" is a key-typed setting, so the subscribe replay
		// delivers it here too. It carries no live state; swallow it before
		// parsing so an empty binding never looks like a bad value.
		if (a_key == "hotkeys.toggle") {
			return UISettingApply::kIgnored;
		}

		nlohmann::json value;
		try {
			value = nlohmann::json::parse(a_valueJson, nullptr, false);
		} catch (...) {
			return UISettingApply::kBadValue;
		}
		if (value.is_discarded()) {
			// Unparseable input for a key we do not own is still just an
			// unknown key; only our own keys deserve the value diagnostic.
			const auto& owned = RetiredSettingKeys();
			const bool ours =
				a_key == "behavior.rampDownAnticipation" ||
				std::find(owned.begin(), owned.end(), a_key) != owned.end();
			return ours ? UISettingApply::kBadValue : UISettingApply::kUnknownKey;
		}

		const auto asString = [&value]() noexcept -> std::string {
			try {
				return value.get<std::string>();
			} catch (...) {
				return {};
			}
		};

		if (a_key == "mode") {
			if (!value.is_string()) {
				return UISettingApply::kBadValue;
			}
			const auto text = asString();
			const auto mode = ParseBehaviorMode(text, a_settings.mode);
			// An unrecognized option string is a bad value, not a silent
			// downgrade: report it so the caller keeps the current mode and
			// logs, exactly like every other typed key here.
			if (text != "manual" && text != "follow_game") {
				return UISettingApply::kBadValue;
			}
			a_settings.mode = mode;
		} else if (a_key == "behavior.autoUnsealWhenSafe") {
			if (!value.is_boolean()) {
				return UISettingApply::kBadValue;
			}
			a_settings.autoUnsealWhenSafe = value.get<bool>();
		} else if (a_key == "behavior.rampDownAnticipation") {
			if (!value.is_boolean()) {
				return UISettingApply::kBadValue;
			}
			a_settings.rampDownAnticipationEnabled = value.get<bool>();
		} else if (a_key == "behavior.safeDwellSeconds") {
			if (!value.is_number()) {
				return UISettingApply::kBadValue;
			}
			a_settings.protocol.safeDwellSeconds = value.get<double>();
		} else if (a_key == "behavior.transitionCooldownSeconds") {
			if (!value.is_number()) {
				return UISettingApply::kBadValue;
			}
			a_settings.protocol.transitionCooldownSeconds = value.get<double>();
		} else if (a_key == "behavior.rejectUnsafeUnseal") {
			if (!value.is_boolean()) {
				return UISettingApply::kBadValue;
			}
			a_settings.protocol.rejectUnsafeUnseal = value.get<bool>();
		} else if (a_key == "animation.automaticStyle") {
			if (!value.is_string()) {
				return UISettingApply::kBadValue;
			}
			a_settings.automaticStyle =
				ParseAnimationStyle(asString(), a_settings.automaticStyle);
		} else if (a_key == "animation.manualStyle") {
			if (!value.is_string()) {
				return UISettingApply::kBadValue;
			}
			a_settings.manualStyle =
				ParseAnimationStyle(asString(), a_settings.manualStyle);
		} else if (a_key == "animation.fullSpeed") {
			if (!value.is_number()) {
				return UISettingApply::kBadValue;
			}
			a_settings.fullAnimationSpeed = static_cast<float>(value.get<double>());
		} else if (a_key == "animation.quickSpeed") {
			if (!value.is_number()) {
				return UISettingApply::kBadValue;
			}
			a_settings.quickAnimationSpeed = static_cast<float>(value.get<double>());
		} else if (a_key == "proxy.enabled") {
			if (!value.is_boolean()) {
				return UISettingApply::kBadValue;
			}
			a_settings.helmetProxyEnabled = value.get<bool>();
		} else if (a_key == "proxy.spring.enabled") {
			if (!value.is_boolean()) {
				return UISettingApply::kBadValue;
			}
			a_settings.helmetDangleEnabled = value.get<bool>();
		} else if (a_key == "proxy.spring.stiffness") {
			if (!value.is_number()) {
				return UISettingApply::kBadValue;
			}
			a_settings.helmetDangle.stiffness = static_cast<float>(value.get<double>());
		} else if (a_key == "proxy.spring.damping") {
			if (!value.is_number()) {
				return UISettingApply::kBadValue;
			}
			a_settings.helmetDangle.damping = static_cast<float>(value.get<double>());
		} else if (a_key == "proxy.spring.movementResponse") {
			if (!value.is_number()) {
				return UISettingApply::kBadValue;
			}
			a_settings.helmetDangle.movementResponse =
				static_cast<float>(value.get<double>());
		} else if (a_key == "proxy.spring.accelerationSmoothing") {
			if (!value.is_number()) {
				return UISettingApply::kBadValue;
			}
			a_settings.helmetDangle.accelerationSmoothing =
				static_cast<float>(value.get<double>());
		} else if (a_key == "proxy.spring.maxAngleDegrees") {
			if (!value.is_number()) {
				return UISettingApply::kBadValue;
			}
			a_settings.helmetDangle.maxAngleDegrees =
				static_cast<float>(value.get<double>());
		} else if (a_key == "proxy.spring.teleportDistance") {
			if (!value.is_number()) {
				return UISettingApply::kBadValue;
			}
			a_settings.helmetDangle.teleportDistance =
				static_cast<float>(value.get<double>());
		} else if (a_key == "proxy.spring.resetDeltaSeconds") {
			if (!value.is_number()) {
				return UISettingApply::kBadValue;
			}
			a_settings.helmetDangle.resetDeltaSeconds =
				static_cast<float>(value.get<double>());
		} else {
			return UISettingApply::kUnknownKey;
		}

		return UISettingApply::kApplied;
	}

	const std::vector<std::string>& RetiredSettingKeys()
	{
		// Survivors deliberately absent: proxy.profilesFile,
		// integration.hideHelmetActorValue, integration.sealScene,
		// integration.unsealScene.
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
			"proxy.enabled",
			"proxy.spring.enabled",
			"proxy.spring.stiffness",
			"proxy.spring.damping",
			"proxy.spring.movementResponse",
			"proxy.spring.accelerationSmoothing",
			"proxy.spring.maxAngleDegrees",
			"proxy.spring.teleportDistance",
			"proxy.spring.resetDeltaSeconds"
		};
		return keys;
	}

	std::vector<std::string> FindRetiredSettingKeys(const nlohmann::json& a_root)
	{
		std::vector<std::string> found;
		if (!a_root.is_object()) {
			return found;
		}
		for (const auto& key : RetiredSettingKeys()) {
			if (HasDottedKey(a_root, key)) {
				found.push_back(key);
			}
		}
		return found;
	}
}
