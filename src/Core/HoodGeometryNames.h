#pragma once

#include "Core/HairGeometryNames.h"

namespace SuitProtocol
{
	// Candidate paths must come from the equipped helmet's ARMA list. Never
	// select an arbitrary hood elsewhere on the actor or the outer helmet shell.
	inline bool IsHelmetHoodModel(std::string_view a_path)
	{
		const auto stem = HairModelStem(a_path);
		return stem.find("flightcap") != std::string::npos ||
			stem.find("flight_cap") != std::string::npos ||
			stem.find("balaclava") != std::string::npos ||
			stem.starts_with("hood_") || stem.find("_hood") != std::string::npos ||
			stem.starts_with("liner_") || stem.find("_liner") != std::string::npos;
	}

	inline bool IsHelmetHoodGeometry(std::string_view a_name, std::string_view a_modelStem)
	{
		if (a_modelStem.empty()) return false;
		std::string name{ a_name };
		for (auto& c : name) {
			if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
		}
		if (!name.starts_with(a_modelStem)) return false;
		std::string_view suffix{ name };
		suffix.remove_prefix(a_modelStem.size());
		// Live Constellation geometry uses _faceBones before its :N index,
		// while the equipped ARMA still names the unsuffixed model. Accept
		// that specific variant, not arbitrary names sharing the model prefix.
		constexpr std::string_view faceBones{ "_facebones" };
		if (suffix.starts_with(faceBones)) suffix.remove_prefix(faceBones.size());
		return suffix.empty() || suffix.front() == ':';
	}
}
