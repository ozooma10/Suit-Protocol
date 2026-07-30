#pragma once

#include "Core/LiveSettings.h"
#include "Core/ProceduralSpring.h"
#include "Core/Types.h"

#include <filesystem>
#include <string>

namespace SuitProtocol
{
	// Everything OSF UI owns lives in the LiveSettings base, so a live apply is
	// `static_cast<LiveSettings&>(settings) = live;` and the load-time-only
	// members below are untouched by construction.
	struct Settings : LiveSettings
	{
		std::string helmetProfilesFile{
			"Data/SFSE/Plugins/SuitProtocol/profiles.json" };
		// Re-reads helmetProfilesFile whenever it changes on disk and moves an
		// already-attached stow to the new transform. Load-time-only because the
		// tuning loop it exists for is "edit the file, watch the helmet move".
		bool helmetProfilesHotReload{ true };
		std::string hideHelmetActorValue{
			"ActorShouldHideSpacesuitHelmetCosmeticBreathable_AV"
		};
		std::string sealScene{ "suitprotocol.transition.seal" };
		std::string unsealScene{ "suitprotocol.transition.unseal" };
	};

	[[nodiscard]] Settings LoadSettings(const std::filesystem::path& a_path);
}

