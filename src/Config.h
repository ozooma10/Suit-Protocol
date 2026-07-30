#pragma once

#include "Core/ProceduralSpring.h"
#include "Core/Types.h"

#include <filesystem>
#include <string>

namespace SuitProtocol
{
	enum class BehaviorMode : std::uint8_t
	{
		kFollowGame,
		kManual
	};

	struct Settings
	{
		BehaviorMode mode{ BehaviorMode::kFollowGame };
		ProtocolConfig protocol;
		AnimationStyle automaticStyle{ AnimationStyle::kFull };
		AnimationStyle manualStyle{ AnimationStyle::kFull };
		bool autoUnsealWhenSafe{ false };
		float fullAnimationSpeed{ 1.0f };
		float quickAnimationSpeed{ 3.5f };
		bool helmetProxyEnabled{ true };
		bool helmetDangleEnabled{ true };
		ProceduralSpringSettings helmetDangle;
		std::string helmetProfilesFile{
			"Data/SFSE/Plugins/SuitProtocol/profiles.json" };
		std::string hideHelmetActorValue{
			"ActorShouldHideSpacesuitHelmetCosmeticBreathable_AV"
		};
		std::string sealScene{ "suitprotocol.transition.seal" };
		std::string unsealScene{ "suitprotocol.transition.unseal" };
	};

	[[nodiscard]] Settings LoadSettings(const std::filesystem::path& a_path);
}

