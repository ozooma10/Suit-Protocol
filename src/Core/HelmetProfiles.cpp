#include "Core/HelmetProfiles.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <fstream>
#include <unordered_set>

#include <nlohmann/json.hpp>

namespace SuitProtocol
{
    namespace
    {
        using Json = nlohmann::json;

        constexpr std::array<std::string_view, 5> kKindNames{ "standard", "compact", "oversized", "integrated", "unsupported" };

        bool ReadVector(const Json& value, std::array<float, 3>& out)
        {
            if (!value.is_array() || value.size() != out.size()) return false;
            std::array<float, 3> parsed{};
            for (std::size_t i = 0; i < parsed.size(); ++i) {
                if (!value[i].is_number()) return false;
                parsed[i] = value[i].get<float>();
                if (!std::isfinite(parsed[i])) return false;
            }
            out = parsed;
            return true;
        }

        // Reads the optional position/rotation/scale keys of one placement.
        bool ReadTransform(const Json& value, ProxyAttachment& out, std::string_view label, std::string& error)
        {
            for (const auto& [key, vector] : { std::pair{ "position", &out.position }, std::pair{ "rotation", &out.rotation } }) {
                if (const auto it = value.find(key); it != value.end() && !ReadVector(*it, *vector)) {
                    error = std::format("{}{} must contain three finite numbers", label, key);
                    return false;
                }
            }
            if (const auto it = value.find("scale"); it != value.end()) {
                const float scale = it->is_number() ? it->get<float>() : 0.0F;
                if (!std::isfinite(scale) || scale <= 0.0F || scale > 10.0F) {
                    error = std::format("{}scale must be a finite number in (0, 10]", label);
                    return false;
                }
                out.scale = scale;
            }
            return true;
        }

        bool ReadAttachment(const Json& value, ProxyAttachment& out, std::string& error)
        {
            if (!value.is_object()) {
                error = "attachment must be an object";
                return false;
            }
            if (const auto it = value.find("node"); it != value.end()) {
                if (!it->is_string() || it->get_ref<const std::string&>().empty()) {
                    error = "attachment node must be a non-empty string";
                    return false;
                }
                out.node = it->get<std::string>();
            }
            return ReadTransform(value, out, "attachment ", error);
        }

        bool ReadMilliseconds(const Json& value, std::string_view key, std::uint32_t& out, std::string& error)
        {
            const auto it = value.find(key);
            if (it == value.end()) return true;
            const auto milliseconds = it->is_number_integer() ? it->get<std::int64_t>() : -1;
            if (milliseconds < 0 || milliseconds > 5000) {
                error = std::format("{} must be an integer in [0, 5000]", key);
                return false;
            }
            out = static_cast<std::uint32_t>(milliseconds);
            return true;
        }

        std::string LegacyStowNode(std::string_view value)
        {
            if (value == "boostpack_right") return "C_BackPack";
            if (value == "hip_right") return "C_Hips";
            if (value == "actor_root") return "$ActorRoot";
            return std::string{ value };
        }

        // Every placement field, shared by a `profiles[]` entry and by the root
        // `default` block: the two carry identical geometry and only `form` is
        // entry-only. out arrives pre-seeded, so an absent key keeps its value.
        bool ReadProfileBody(const Json& value, HelmetProfile& out, std::string& error)
        {
            if (const auto it = value.find("profile"); it != value.end()) {
                const auto kind = it->is_string() ? it->get<std::string>() : std::string{};
                const auto found = std::ranges::find(kKindNames, kind);
                if (found == kKindNames.end()) {
                    error = "unknown classification '" + kind + "'";
                    return false;
                }
                out.kind = static_cast<HelmetProfileKind>(found - kKindNames.begin());
            }

            // Schema-1 legacy fields describe the stowed transform.
            if (const auto it = value.find("stow"); it != value.end() && it->is_string()) {
                out.stow.node = LegacyStowNode(it->get_ref<const std::string&>());
            }
            if (!ReadTransform(value, out.stow, "", error)) return false;
            if (const auto it = value.find("stowAttachment"); it != value.end() && !ReadAttachment(*it, out.stow, error)) return false;
            if (const auto it = value.find("handoffAttachment"); it != value.end() && !ReadAttachment(*it, out.handoff, error)) return false;
            return ReadMilliseconds(value, "handoffHoldMs", out.handoffHoldMs, error) &&
                ReadMilliseconds(value, "handoffSettleMs", out.handoffSettleMs, error);
        }
    }

    bool HelmetProfileSet::Load(const std::filesystem::path& path, std::string& error)
    {
        std::ifstream input{ path };
        if (!input) {
            error = "file not found";
            return false;
        }
        return Load(input, error);
    }

    bool HelmetProfileSet::Load(std::istream& input, std::string& error)
    {
        try {
            const Json root = Json::parse(input, nullptr, true, true);
            if (!root.is_object()) {
                error = "root must be an object";
                return false;
            }
            if (root.value("schema", 0) != 1) {
                error = "unsupported or missing schema (expected 1)";
                return false;
            }

            // The optional root `default` block re-homes the fallback placement
            // every helmet without its own entry uses. Parsed before `profiles`
            // so each entry inherits it and only overrides what it names.
            HelmetProfile fallback = Default();
            if (const auto it = root.find("default"); it != root.end()) {
                if (!it->is_object()) {
                    error = "default must be an object";
                    return false;
                }
                if (!ReadProfileBody(*it, fallback, error)) {
                    error = "default: " + error;
                    return false;
                }
            }

            const auto profiles = root.find("profiles");
            if (profiles == root.end() || !profiles->is_array()) {
                error = "profiles must be an array";
                return false;
            }
            std::vector<HelmetProfile> parsed;
            std::unordered_set<std::string> seenForms;
            for (std::size_t index = 0; index < profiles->size(); ++index) {
                const Json& value = (*profiles)[index];
                const auto form = value.is_object() ? value.find("form") : value.end();
                if (form == value.end() || !form->is_string() || form->get_ref<const std::string&>().empty()) {
                    error = std::format("profile {} must be an object with a non-empty form", index);
                    return false;
                }
                HelmetProfile profile = fallback;
                profile.form = form->get<std::string>();
                if (!seenForms.insert(profile.form).second) {
                    error = "duplicate profile form '" + profile.form + "'";
                    return false;
                }
                if (!ReadProfileBody(value, profile, error)) {
                    error = std::format("profile {}: {}", index, error);
                    return false;
                }
                parsed.push_back(std::move(profile));
            }

            m_profiles = std::move(parsed);
            m_fallback = std::move(fallback);
            error.clear();
            return true;
        } catch (const std::exception& e) {
            error = e.what();
            return false;
        }
    }

    const HelmetProfile& HelmetProfileSet::Default() noexcept
    {
        static const HelmetProfile profile;
        return profile;
    }

    std::string_view HelmetProfileSet::KindName(HelmetProfileKind kind) noexcept
    {
        const auto index = static_cast<std::size_t>(kind);
        return index < kKindNames.size() ? kKindNames[index] : kKindNames[0];
    }
}
