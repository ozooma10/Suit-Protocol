#include "Core/HelmetProfiles.h"

#include <cmath>
#include <fstream>
#include <unordered_set>

#include <nlohmann/json.hpp>

namespace SuitProtocol
{
	namespace
	{
		using Json = nlohmann::json;

		[[nodiscard]] bool ReadVector(
			const Json& a_value, std::array<float, 3>& a_out)
		{
			if (!a_value.is_array() || a_value.size() != a_out.size()) {
				return false;
			}

			std::array<float, 3> parsed{};
			for (std::size_t i = 0; i < parsed.size(); ++i) {
				if (!a_value[i].is_number()) {
					return false;
				}
				parsed[i] = a_value[i].get<float>();
				if (!std::isfinite(parsed[i])) {
					return false;
				}
			}
			a_out = parsed;
			return true;
		}

		[[nodiscard]] bool ReadAttachment(
			const Json& a_value, ProxyAttachment& a_out, std::string& a_error)
		{
			if (!a_value.is_object()) {
				a_error = "attachment must be an object";
				return false;
			}

			if (const auto it = a_value.find("node"); it != a_value.end()) {
				if (!it->is_string() || it->get_ref<const std::string&>().empty()) {
					a_error = "attachment node must be a non-empty string";
					return false;
				}
				a_out.node = it->get<std::string>();
			}
			if (const auto it = a_value.find("position"); it != a_value.end() &&
			    !ReadVector(*it, a_out.position)) {
				a_error = "attachment position must contain three finite numbers";
				return false;
			}
			if (const auto it = a_value.find("rotation"); it != a_value.end() &&
			    !ReadVector(*it, a_out.rotation)) {
				a_error = "attachment rotation must contain three finite numbers";
				return false;
			}
			if (const auto it = a_value.find("scale"); it != a_value.end()) {
				if (!it->is_number()) {
					a_error = "attachment scale must be numeric";
					return false;
				}
				const float scale = it->get<float>();
				if (!std::isfinite(scale) || scale <= 0.0F || scale > 10.0F) {
					a_error = "attachment scale must be finite and in (0, 10]";
					return false;
				}
				a_out.scale = scale;
			}
			return true;
		}

		[[nodiscard]] bool ParseKind(
			std::string_view a_value, HelmetProfileKind& a_out)
		{
			if (a_value == "standard") {
				a_out = HelmetProfileKind::kStandard;
			} else if (a_value == "compact") {
				a_out = HelmetProfileKind::kCompact;
			} else if (a_value == "oversized") {
				a_out = HelmetProfileKind::kOversized;
			} else if (a_value == "integrated") {
				a_out = HelmetProfileKind::kIntegrated;
			} else if (a_value == "unsupported") {
				a_out = HelmetProfileKind::kUnsupported;
			} else {
				return false;
			}
			return true;
		}

		[[nodiscard]] std::string LegacyStowNode(std::string_view a_value)
		{
			if (a_value == "boostpack_right") {
				return "C_BackPack";
			}
			if (a_value == "hip_right") {
				return "C_Hips";
			}
			if (a_value == "actor_root") {
				return "$ActorRoot";
			}
			return std::string{ a_value };
		}
	}

	bool HelmetProfileSet::Load(
		const std::filesystem::path& a_path, std::string& a_error)
	{
		std::ifstream input{ a_path };
		if (!input) {
			a_error = "file not found";
			return false;
		}
		return Load(input, a_error);
	}

	bool HelmetProfileSet::Load(std::istream& a_input, std::string& a_error)
	{
		try {
			const Json root = Json::parse(a_input, nullptr, true, true);
			if (!root.is_object()) {
				a_error = "root must be an object";
				return false;
			}
			if (root.value("schema", 0) != 1) {
				a_error = "unsupported or missing schema (expected 1)";
				return false;
			}

			const auto profilesIt = root.find("profiles");
			if (profilesIt == root.end() || !profilesIt->is_array()) {
				a_error = "profiles must be an array";
				return false;
			}

			std::vector<HelmetProfile> parsed;
			std::unordered_set<std::string> seenForms;
			parsed.reserve(profilesIt->size());

			for (std::size_t index = 0; index < profilesIt->size(); ++index) {
				const Json& value = (*profilesIt)[index];
				if (!value.is_object()) {
					a_error = "profile " + std::to_string(index) + " must be an object";
					return false;
				}

				HelmetProfile profile = Default();
				const auto formIt = value.find("form");
				if (formIt == value.end() || !formIt->is_string() ||
				    formIt->get_ref<const std::string&>().empty()) {
					a_error = "profile " + std::to_string(index) +
					          " requires a non-empty form";
					return false;
				}
				profile.form = formIt->get<std::string>();
				if (!seenForms.insert(profile.form).second) {
					a_error = "duplicate profile form '" + profile.form + "'";
					return false;
				}

				const std::string kind = value.value("profile", "standard");
				if (!ParseKind(kind, profile.kind)) {
					a_error = "profile " + std::to_string(index) +
					          " has unknown classification '" + kind + "'";
					return false;
				}

				// Schema-1 legacy fields describe the stowed transform.
				if (const auto it = value.find("stow"); it != value.end() &&
				    it->is_string()) {
					profile.stow.node = LegacyStowNode(it->get_ref<const std::string&>());
				}
				if (const auto it = value.find("position"); it != value.end() &&
				    !ReadVector(*it, profile.stow.position)) {
					a_error = "profile " + std::to_string(index) +
					          " position must contain three finite numbers";
					return false;
				}
				if (const auto it = value.find("rotation"); it != value.end() &&
				    !ReadVector(*it, profile.stow.rotation)) {
					a_error = "profile " + std::to_string(index) +
					          " rotation must contain three finite numbers";
					return false;
				}
				if (const auto it = value.find("scale"); it != value.end()) {
					if (!it->is_number()) {
						a_error = "profile " + std::to_string(index) +
						          " scale must be numeric";
						return false;
					}
					const float scale = it->get<float>();
					if (!std::isfinite(scale) || scale <= 0.0F || scale > 10.0F) {
						a_error = "profile " + std::to_string(index) +
						          " scale must be finite and in (0, 10]";
						return false;
					}
					profile.stow.scale = scale;
				}

				if (const auto it = value.find("handAttachment");
				    it != value.end() &&
				    !ReadAttachment(*it, profile.hand, a_error)) {
					a_error = "profile " + std::to_string(index) + ": " + a_error;
					return false;
				}
				if (const auto it = value.find("stowAttachment");
				    it != value.end() &&
				    !ReadAttachment(*it, profile.stow, a_error)) {
					a_error = "profile " + std::to_string(index) + ": " + a_error;
					return false;
				}

				parsed.push_back(std::move(profile));
			}

			_profiles = std::move(parsed);
			a_error.clear();
			return true;
		} catch (const std::exception& e) {
			a_error = e.what();
			return false;
		}
	}

	const HelmetProfile& HelmetProfileSet::Default() noexcept
	{
		static const HelmetProfile profile;
		return profile;
	}

	std::string_view HelmetProfileSet::KindName(
		HelmetProfileKind a_kind) noexcept
	{
		switch (a_kind) {
		case HelmetProfileKind::kCompact:
			return "compact";
		case HelmetProfileKind::kOversized:
			return "oversized";
		case HelmetProfileKind::kIntegrated:
			return "integrated";
		case HelmetProfileKind::kUnsupported:
			return "unsupported";
		case HelmetProfileKind::kStandard:
		default:
			return "standard";
		}
	}
}
