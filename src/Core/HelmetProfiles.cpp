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
			return ValidateProxyAttachment(a_out, a_error);
		}

		[[nodiscard]] bool ReadMilliseconds(
			const Json& a_value, std::string_view a_key,
			std::uint32_t& a_out, std::string& a_error)
		{
			const auto it = a_value.find(a_key);
			if (it == a_value.end()) {
				return true;
			}
			if (!it->is_number_integer()) {
				a_error = std::string{ a_key } + " must be an integer in [0, 5000]";
				return false;
			}
			const auto value = it->get<std::int64_t>();
			if (value < 0 || value > 5000) {
				a_error = std::string{ a_key } + " must be an integer in [0, 5000]";
				return false;
			}
			a_out = static_cast<std::uint32_t>(value);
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

		// Every placement field, shared by a `profiles[]` entry and by the root
		// `default` block: the two carry identical geometry and only `form` is
		// entry-only. a_out arrives pre-seeded, so an absent key keeps its value.
		[[nodiscard]] bool ReadProfileBody(
			const Json& a_value, HelmetProfile& a_out, std::string& a_error)
		{
			if (const auto it = a_value.find("profile"); it != a_value.end()) {
				const std::string kind = it->is_string() ?
					it->get<std::string>() : std::string{};
				if (!ParseKind(kind, a_out.kind)) {
					a_error = "unknown classification '" + kind + "'";
					return false;
				}
			}

			// Schema-1 legacy fields describe the stowed transform.
			if (const auto it = a_value.find("stow"); it != a_value.end() &&
			    it->is_string()) {
				a_out.stow.node = LegacyStowNode(it->get_ref<const std::string&>());
			}
			if (const auto it = a_value.find("position"); it != a_value.end() &&
			    !ReadVector(*it, a_out.stow.position)) {
				a_error = "position must contain three finite numbers";
				return false;
			}
			if (const auto it = a_value.find("rotation"); it != a_value.end() &&
			    !ReadVector(*it, a_out.stow.rotation)) {
				a_error = "rotation must contain three finite numbers";
				return false;
			}
			if (const auto it = a_value.find("scale"); it != a_value.end()) {
				if (!it->is_number()) {
					a_error = "scale must be numeric";
					return false;
				}
				const float scale = it->get<float>();
				if (!std::isfinite(scale) || scale <= 0.0F || scale > 10.0F) {
					a_error = "scale must be finite and in (0, 10]";
					return false;
				}
				a_out.stow.scale = scale;
			}

			if (const auto it = a_value.find("stowAttachment"); it != a_value.end() &&
			    !ReadAttachment(*it, a_out.stow, a_error)) {
				return false;
			}
			if (const auto it = a_value.find("handoffAttachment");
			    it != a_value.end() && !ReadAttachment(*it, a_out.handoff, a_error)) {
				return false;
			}
			if (!ReadMilliseconds(a_value, "handoffHoldMs", a_out.handoffHoldMs, a_error) ||
			    !ReadMilliseconds(a_value, "handoffSettleMs", a_out.handoffSettleMs, a_error)) {
				return false;
			}
			return true;
		}
	}

	bool ValidateProxyAttachment(
		const ProxyAttachment& a_attachment, std::string& a_error,
		std::string_view a_label) noexcept
	{
		if (a_attachment.node.empty()) {
			a_error = std::string{ a_label } + " node must be non-empty";
			return false;
		}
		for (const auto value : a_attachment.position) {
			if (!std::isfinite(value)) {
				a_error = std::string{ a_label } + " position must contain finite values";
				return false;
			}
		}
		for (const auto value : a_attachment.rotation) {
			if (!std::isfinite(value)) {
				a_error = std::string{ a_label } + " rotation must contain finite values";
				return false;
			}
		}
		if (!std::isfinite(a_attachment.scale) ||
			a_attachment.scale <= 0.0F || a_attachment.scale > 10.0F) {
			a_error = std::string{ a_label } + " scale must be finite and in (0, 10]";
			return false;
		}
		return true;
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

			// The optional root `default` block re-homes the fallback placement
			// every helmet without its own entry uses. Parsed before `profiles`
			// so each entry inherits it and only overrides what it names.
			HelmetProfile fallback = Default();
			if (const auto it = root.find("default"); it != root.end()) {
				if (!it->is_object()) {
					a_error = "default must be an object";
					return false;
				}
				if (!ReadProfileBody(*it, fallback, a_error)) {
					a_error = "default: " + a_error;
					return false;
				}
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

				HelmetProfile profile = fallback;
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

				if (!ReadProfileBody(value, profile, a_error)) {
					a_error = "profile " + std::to_string(index) + ": " + a_error;
					return false;
				}

				parsed.push_back(std::move(profile));
			}

			_profiles = std::move(parsed);
			_fallback = std::move(fallback);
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
