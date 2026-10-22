#include "Config.h"

#include <nlohmann/json.hpp>

namespace SuitProtocol
{
    namespace
    {
        template <class T>
        void ReadValue(const nlohmann::json& section, std::string_view key, T& out)
        {
            const auto it = section.find(key);
            if (it == section.end()) return;
            if (const auto* value = it->template get_ptr<const T*>()) out = *value;
        }

        const nlohmann::json& Section(const nlohmann::json& root, std::string_view name)
        {
            static const nlohmann::json empty = nlohmann::json::object();
            const auto it = root.find(name);
            return it != root.end() && it->is_object() ? *it : empty;
        }
    }

    Settings LoadSettings(const std::filesystem::path& path)
    {
        Settings settings;
        try {
            std::ifstream input{ path };
            if (!input) return settings;
            const auto root = nlohmann::json::parse(input, nullptr, true, true);

            const auto& proxy = Section(root, "proxy");
            ReadValue(proxy, "profilesFile", settings.helmetProfilesFile);
            ReadValue(proxy, "profilesHotReload", settings.helmetProfilesHotReload);
            ReadValue(proxy, "modelFitsDirectory", settings.helmetFitsDirectory);
        } catch (const std::exception& e) {
            REX::ERROR("[Config] failed to parse '{}': {}", path.string(), e.what());
        }
        return settings;
    }
}
