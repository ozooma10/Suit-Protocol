#pragma once

#include "Core/Types.h"

namespace SuitProtocol
{
	struct LiveSettings
	{
		BehaviorMode   mode{ BehaviorMode::kFollowGame };
		ProtocolConfig protocol;
		AnimationStyle automaticStyle{ AnimationStyle::kFull };
		AnimationStyle manualStyle{ AnimationStyle::kFull };
		bool  autoUnsealWhenSafe{ false };
		bool  rampDownAnticipationEnabled{ true };
		float fullAnimationSpeed{ 1.0F };
		float quickAnimationSpeed{ 3.5F };
		bool  helmetProxyEnabled{ true };

		bool operator==(const LiveSettings&) const = default;
	};
}
