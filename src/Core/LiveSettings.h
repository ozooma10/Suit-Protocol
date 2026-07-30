#pragma once

#include "Core/ProceduralSpring.h"
#include "Core/Types.h"

namespace SuitProtocol
{
	// The subset of Settings that OSF UI owns and that may change at runtime.
	// Deliberately free of std::string: it rides RuntimeService's command
	// variant, and the four load-time-only strings must never be reachable from
	// a live-apply path.
	//
	// These member initializers ARE the OSF UI schema defaults (see
	// Core/SettingsSchema.h). A default-constructed LiveSettings is exactly the
	// shipped-settings.json behavior, which is what makes "OSF UI absent" a
	// no-op. TestUISchemaDefaultsMatchRuntimeDefaults keeps the two in step.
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
		bool  helmetDangleEnabled{ true };
		ProceduralSpringSettings helmetDangle;

		bool operator==(const LiveSettings&) const = default;
	};
}
