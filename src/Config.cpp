#include "Config.h"

#include "Core/SettingsBridge.h"

#include <nlohmann/json.hpp>

namespace SuitProtocol
{
	namespace
	{
		template <class T>
		void ReadValue(
			const nlohmann::json& a_json, std::string_view a_key, T& a_value)
		{
			const auto it = a_json.find(a_key);
			if (it != a_json.end()) {
				if (const auto* value = it->template get_ptr<const T*>()) {
					a_value = *value;
				}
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

			if (const auto retired = FindRetiredSettingKeys(root); !retired.empty()) {
				std::string list;
				for (const auto& key : retired) {
					if (!list.empty()) {
						list += ", ";
					}
					list += key;
				}
				REX::WARN(
					"[Config] {} setting(s) in '{}' are NO LONGER READ and were ignored: {} "
					"- they moved to the in-game OSF UI settings menu under \"Suit Protocol\" "
					"(delete them to silence this)",
					retired.size(), a_path.string(), list);
			}

			if (const auto it = root.find("proxy"); it != root.end() && it->is_object()) {
				ReadValue(*it, "profilesFile", settings.helmetProfilesFile);
				ReadValue(*it, "profilesHotReload", settings.helmetProfilesHotReload);
			}

			if (const auto it = root.find("integration"); it != root.end() && it->is_object()) {
				ReadValue(*it, "hideHelmetActorValue", settings.hideHelmetActorValue);
				ReadValue(*it, "sealScene", settings.sealScene);
				ReadValue(*it, "unsealScene", settings.unsealScene);
				ReadValue(*it, "sealFromHoldScene", settings.sealFromHoldScene);
				ReadValue(*it, "manualUnsealHoldMaleScene", settings.manualUnsealHoldMaleScene);
				ReadValue(*it, "manualUnsealHoldFemaleScene", settings.manualUnsealHoldFemaleScene);
				ReadValue(*it, "helmetHoldMaleScene", settings.helmetHoldMaleScene);
				ReadValue(*it, "helmetHoldFemaleScene", settings.helmetHoldFemaleScene);
			}
		} catch (const std::exception& e) {
			REX::ERROR("[Config] failed to parse '{}': {}", a_path.string(), e.what());
		}
		return settings;
	}
}
