#include "Core/HelmetFitCatalog.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <set>
#include <stdexcept>
#include <vector>

#include <nlohmann/json.hpp>

namespace SuitProtocol
{
    namespace
    {
        std::string Path(std::string_view value)
        {
            std::string result{ value };
            for (auto& c : result) {
                if (c == '\\') c = '/';
                else if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
            }
            for (const auto prefix : { "./", "data/", "meshes/" }) {
                if (result.starts_with(prefix)) result.erase(0, std::char_traits<char>::length(prefix));
            }
            return result;
        }

        std::string ReadPath(const nlohmann::json& row, const char* key)
        {
            auto path = Path(row.at(key).get<std::string>());
            if (path.empty() || path.size() > 1024 || path.front() == '/' || path.find(':') != path.npos ||
                path.find('\0') != path.npos || !path.ends_with(".nif")) throw std::runtime_error("invalid model path");
            for (const auto& part : std::filesystem::path{ path }) {
                if (part == ".." || part == ".") throw std::runtime_error("model path contains traversal");
            }
            return path;
        }

        template <std::size_t N>
        std::array<float, N> Numbers(const nlohmann::json& row, const char* key, float limit)
        {
            const auto& value = row.at(key);
            if (!value.is_array() || value.size() != N) throw std::runtime_error("invalid transform dimensions");
            std::array<float, N> result;
            for (std::size_t i = 0; i < N; ++i) {
                if (!value[i].is_number()) throw std::runtime_error("transform must contain numbers");
                result[i] = value[i].get<float>();
                if (!std::isfinite(result[i]) || std::abs(result[i]) > limit) throw std::runtime_error("transform out of range");
            }
            return result;
        }

        void CheckRotation(const std::array<float, 9>& r)
        {
            for (int a = 0; a < 3; ++a) {
                for (int b = 0; b < 3; ++b) {
                    float dot{};
                    for (int k = 0; k < 3; ++k) dot += r[k * 3 + a] * r[k * 3 + b];
                    if (std::abs(dot - (a == b ? 1.0F : 0.0F)) > 0.001F) throw std::runtime_error("rotation is not orthonormal");
                }
            }
            const auto det = r[0] * (r[4] * r[8] - r[5] * r[7]) - r[1] * (r[3] * r[8] - r[5] * r[6]) +
                r[2] * (r[3] * r[7] - r[4] * r[6]);
            if (std::abs(det - 1.0F) > 0.001F) throw std::runtime_error("rotation must not reflect geometry");
        }
    }

    void HelmetFitCatalog::Parse(std::istream& input, Entries& entries)
    {
        const auto root = nlohmann::json::parse(input, nullptr, true, true);
        if (root.at("schema") != 1 || root.at("reference") != "constellation-v1" || !root.at("fits").is_array())
            throw std::runtime_error("expected schema 1, reference constellation-v1 and fits array");
        if (root["fits"].size() > 16384) throw std::runtime_error("too many model fits");
        std::set<std::pair<std::string, std::string>> seen;
        for (const auto& row : root["fits"]) {
            auto entry = std::make_unique<Entry>();
            entry->ground = ReadPath(row, "ground");
            entry->worn = ReadPath(row, "worn");
            const auto key = std::pair{ entry->ground, entry->worn };
            if (!seen.insert(key).second) throw std::runtime_error("duplicate normalized model pair");
            entry->disabled = row.value("disabled", false);
            if (!entry->disabled) {
                entry->id = row.at("id").get<std::string>();
                if (entry->id.empty() || entry->id.size() > 128 || entry->id.find_first_of("\r\n\t") != entry->id.npos ||
                    entry->id.find('\0') != entry->id.npos) throw std::runtime_error("invalid fit id");
                entry->fit = { entry->id, entry->ground, entry->worn, Numbers<9>(row, "rotation", 1.001F),
                    Numbers<3>(row, "translation", 2.0F) };
                CheckRotation(entry->fit.rotation);
            }
            entries[key] = std::move(entry);
        }
    }

    bool HelmetFitCatalog::Load(std::istream& input, std::string& error)
    {
        try {
            Entries parsed;
            Parse(input, parsed);
            m_entries = std::move(parsed);
            error.clear();
            return true;
        } catch (const std::exception& e) { error = e.what(); return false; }
    }

    bool HelmetFitCatalog::LoadDirectory(const std::filesystem::path& directory, std::string& error)
    {
        try {
            Entries parsed;
            std::vector<std::filesystem::path> paths;
            if (std::filesystem::exists(directory)) {
                for (const auto& file : std::filesystem::directory_iterator{ directory }) {
                    if (file.is_regular_file() && Path(file.path().extension().string()) == ".json") paths.push_back(file.path());
                }
            }
            std::ranges::sort(paths);
            for (const auto& path : paths) {
                try {
                    if (std::filesystem::file_size(path) > 16 * 1024 * 1024) throw std::runtime_error("fit file exceeds 16 MiB");
                    std::ifstream input{ path };
                    if (!input) throw std::runtime_error("cannot read fit file");
                    Parse(input, parsed);
                } catch (const std::exception& e) { throw std::runtime_error(path.string() + ": " + e.what()); }
            }
            m_entries = std::move(parsed);
            error.clear();
            return true;
        } catch (const std::exception& e) { error = e.what(); return false; }
    }

    const HelmetModelFit* HelmetFitCatalog::Find(std::string_view ground, std::string_view worn) const
    {
        const auto it = m_entries.find({ Path(ground), Path(worn) });
        if (it != m_entries.end()) return it->second->disabled ? nullptr : &it->second->fit;
        return FindHelmetModelFit(ground, worn);
    }

    bool HelmetFitCatalog::Disabled(std::string_view ground, std::string_view worn) const
    {
        const auto it = m_entries.find({ Path(ground), Path(worn) });
        return it != m_entries.end() && it->second->disabled;
    }
}
