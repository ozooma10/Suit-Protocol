#pragma once

#include "Core/Types.h"

namespace SuitProtocol
{
	struct LiveSettings
	{
		BehaviorMode   mode{ BehaviorMode::kFollowGame };
		ProtocolConfig protocol;
		AnimationStyle automaticStyle{ AnimationStyle::kAdaptive };
		AnimationStyle manualStyle{ AnimationStyle::kAdaptive };
		bool  autoUnsealWhenSafe{ true };
		bool  rampDownAnticipationEnabled{ true };
		bool  tacticalSealInCombat{ true };
		float combatUnsealHoldSeconds{ 4.0F };
		float fullAnimationSpeed{ 1.0F };
		float quickAnimationSpeed{ 5.5F };
		bool  helmetProxyEnabled{ true };

		bool operator==(const LiveSettings&) const = default;
	};
}
