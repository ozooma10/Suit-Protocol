#pragma once

#include <string>
#include <string_view>

namespace SuitProtocol
{
	inline std::string HairModelStem(std::string_view a_path)
	{
		a_path.remove_prefix(a_path.find_last_of("/\\") == std::string_view::npos ?
			0 : a_path.find_last_of("/\\") + 1);
		if (const auto dot = a_path.find_last_of('.'); dot != std::string_view::npos) {
			a_path = a_path.substr(0, dot);
		}
		std::string result{ a_path };
		for (auto& c : result) {
			if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
		}
		return result;
	}

	// Used only within BSFaceGenNiNodeSkinned. Vanilla render-geometry names
	// include _Hair_; custom names must match a selected scalp-hair part's model.
	// Avoid broad "hair" substring tests that also match eyebrows/facial hair.
	inline bool IsScalpHairGeometry(std::string_view a_name, std::string_view a_modelStem = {})
	{
		std::string name{ a_name };
		for (auto& c : name) {
			if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
		}
		if (name.find("facialhair") != std::string::npos ||
			name.find("facial_hair") != std::string::npos) return false;
		if (name.find("_hair_") != std::string::npos || name.starts_with("hair_")) return true;
		if (a_modelStem.empty() || !name.starts_with(a_modelStem)) return false;
		return name.size() == a_modelStem.size() || name[a_modelStem.size()] == ':';
	}
}
