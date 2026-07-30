#pragma once

#include "Core/LiveSettings.h"
#include "Core/Types.h"

#include <filesystem>
#include <string>

namespace SuitProtocol
{
	struct Settings : LiveSettings
	{
		std::string helmetProfilesFile{
			"Data/SFSE/Plugins/SuitProtocol/profiles.json" };
		bool helmetProfilesHotReload{ true };
		std::string hideHelmetActorValue{
			"ActorShouldHideSpacesuitHelmetCosmeticBreathable_AV"
		};
		std::string sealScene{ "suitprotocol.transition.seal" };
		std::string unsealScene{ "suitprotocol.transition.unseal" };
	};

	[[nodiscard]] Settings LoadSettings(const std::filesystem::path& a_path);
}

