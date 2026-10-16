#pragma once

#include "Core/Types.h"

namespace SuitProtocol
{
	struct LiveSettings
	{
		BehaviorMode   mode{ BehaviorMode::kAutomatic };
		ProtocolConfig protocol;
		AnimationStyle automaticStyle{ AnimationStyle::kAdaptive };
		AnimationStyle manualStyle{ AnimationStyle::kAdaptive };
		// Automatic motion keeps waiting this long after combat ends.
		float combatUnsealHoldSeconds{ 4.0F };
		bool  helmetProxyEnabled{ true };

		bool operator==(const LiveSettings&) const = default;
	};
}
