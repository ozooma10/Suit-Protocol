#include "Config.h"

#include "Core/SettingsBridge.h"

#include <nlohmann/json.hpp>

namespace SuitProtocol
{
	namespace
	{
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

			// Every tunable moved to the OSF UI settings menu, so a file left
			// over from an older install would silently stop taking effect.
			// Name the dead keys once, before the surviving reads, so the
			// warning still fires if one of those reads throws.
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
				Read(*it, "profilesFile", settings.helmetProfilesFile);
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
