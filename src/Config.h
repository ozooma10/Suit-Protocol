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
		std::string sealFromHoldScene{ "suitprotocol.transition.seal.from_hold" };
		std::string manualUnsealHoldMaleScene{
			"suitprotocol.transition.unseal_hold.male" };
		std::string manualUnsealHoldFemaleScene{
			"suitprotocol.transition.unseal_hold.female" };
		std::string helmetHoldMaleScene{
			"suitprotocol.gesture.helmet_hold.male" };
		std::string helmetHoldFemaleScene{
			"suitprotocol.gesture.helmet_hold.female" };
	};

	[[nodiscard]] Settings LoadSettings(const std::filesystem::path& a_path);
}

