#include "Config.h"

#include "Core/SettingsBridge.h"

#include <nlohmann/json.hpp>

namespace SuitProtocol
{
	namespace
	{
		// Every surviving settings.json key is a string since the tunables moved
		// to OSF UI. Checking the type instead of letting get<std::string>()
		// throw matters: one wrong-typed value used to unwind to the catch below
		// and silently abandon every read after it.
		void ReadString(
			const nlohmann::json& a_json, std::string_view a_key, std::string& a_value)
		{
			const auto it = a_json.find(a_key);
			if (it != a_json.end() && it->is_string()) {
				a_value = it->get_ref<const std::string&>();
			}
		}

		void ReadBool(
			const nlohmann::json& a_json, std::string_view a_key, bool& a_value)
		{
			const auto it = a_json.find(a_key);
			if (it != a_json.end() && it->is_boolean()) {
				a_value = it->get<bool>();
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
				ReadString(*it, "profilesFile", settings.helmetProfilesFile);
				ReadBool(*it, "profilesHotReload", settings.helmetProfilesHotReload);
			}

			if (const auto it = root.find("integration"); it != root.end() && it->is_object()) {
				ReadString(*it, "hideHelmetActorValue", settings.hideHelmetActorValue);
				ReadString(*it, "sealScene", settings.sealScene);
				ReadString(*it, "unsealScene", settings.unsealScene);
			}
		} catch (const std::exception& e) {
			REX::ERROR("[Config] failed to parse '{}': {}", a_path.string(), e.what());
		}
		return settings;
	}
}
