#include "Config.h"

#include <nlohmann/json.hpp>

namespace SuitProtocol
{
	namespace
	{
		AnimationStyle ParseStyle(const std::string& a_value, AnimationStyle a_fallback)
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

		template <class T>
		void Read(const nlohmann::json& a_json, std::string_view a_key, T& a_value)
		{
			const auto it = a_json.find(a_key);
			if (it != a_json.end() && !it->is_null()) {
				a_value = it->get<T>();
			}
		}
	}

	Settings LoadSettings(const std::filesystem::path& a_path)
	{
		Settings settings;
		try {
			std::ifstream input{ a_path };
			if (!input) {
				return settings;
			}
			const auto root = nlohmann::json::parse(input, nullptr, true, true);

			std::string mode{ "follow_game" };
			Read(root, "mode", mode);
			settings.mode = mode == "manual" ? BehaviorMode::kManual : BehaviorMode::kFollowGame;

			if (const auto it = root.find("behavior"); it != root.end() && it->is_object()) {
				Read(*it, "autoUnsealWhenSafe", settings.autoUnsealWhenSafe);
				Read(*it, "safeDwellSeconds", settings.protocol.safeDwellSeconds);
				Read(*it, "transitionCooldownSeconds", settings.protocol.transitionCooldownSeconds);
				Read(*it, "rejectUnsafeUnseal", settings.protocol.rejectUnsafeUnseal);
			}

			if (const auto it = root.find("animation"); it != root.end() && it->is_object()) {
				std::string automatic{ "full" };
				std::string manual{ "full" };
				Read(*it, "automaticStyle", automatic);
				Read(*it, "manualStyle", manual);
				settings.automaticStyle = ParseStyle(automatic, settings.automaticStyle);
				settings.manualStyle = ParseStyle(manual, settings.manualStyle);
				Read(*it, "fullSpeed", settings.fullAnimationSpeed);
				Read(*it, "quickSpeed", settings.quickAnimationSpeed);
			}

			if (const auto it = root.find("proxy"); it != root.end() && it->is_object()) {
				Read(*it, "enabled", settings.helmetProxyEnabled);
				Read(*it, "profilesFile", settings.helmetProfilesFile);
				if (const auto spring = it->find("spring");
				    spring != it->end() && spring->is_object()) {
					Read(*spring, "enabled", settings.helmetDangleEnabled);
					Read(*spring, "stiffness", settings.helmetDangle.stiffness);
					Read(*spring, "damping", settings.helmetDangle.damping);
					Read(*spring, "movementResponse",
						settings.helmetDangle.movementResponse);
					Read(*spring, "accelerationSmoothing",
						settings.helmetDangle.accelerationSmoothing);
					Read(*spring, "maxAngleDegrees",
						settings.helmetDangle.maxAngleDegrees);
					Read(*spring, "teleportDistance",
						settings.helmetDangle.teleportDistance);
					Read(*spring, "resetDeltaSeconds",
						settings.helmetDangle.resetDeltaSeconds);
				}
			}

			if (const auto it = root.find("integration"); it != root.end() && it->is_object()) {
				Read(*it, "hideHelmetActorValue", settings.hideHelmetActorValue);
				Read(*it, "sealScene", settings.sealScene);
				Read(*it, "unsealScene", settings.unsealScene);
			}
		} catch (const std::exception& e) {
			REX::ERROR("[Config] failed to parse '{}': {}", a_path.string(), e.what());
		}
		return settings;
	}
}

