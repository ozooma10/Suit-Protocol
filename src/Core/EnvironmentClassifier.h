#pragma once

#include "Core/Types.h"

#include <optional>

namespace SuitProtocol
{
	enum class EnvironmentSource : std::uint8_t
	{
		kUnknown,
		kExplicit,
		kNotSealedKeyword,
		kPlanetAtmosphere,
		kVanillaPolicy
	};

	struct EnvironmentEvidence
	{
		std::optional<EnvironmentClass> explicitReport;
		bool                            notSealedEnvironment{ false };
		bool                            exterior{ false };
		std::optional<bool>             breathablePlanetAtmosphere;
		bool                            vanillaBreathablePolicy{ false };
	};

	struct EnvironmentClassification
	{
		EnvironmentClass  environment{ EnvironmentClass::kUnknown };
		EnvironmentSource source{ EnvironmentSource::kUnknown };

		bool operator==(const EnvironmentClassification&) const = default;
	};

	[[nodiscard]] constexpr EnvironmentClassification ClassifyEnvironment(
		const EnvironmentEvidence& a_evidence)
	{
		if (a_evidence.explicitReport &&
			*a_evidence.explicitReport != EnvironmentClass::kUnknown) {
			return { *a_evidence.explicitReport, EnvironmentSource::kExplicit };
		}

		if (a_evidence.notSealedEnvironment) {
			return {
				EnvironmentClass::kExposed,
				EnvironmentSource::kNotSealedKeyword
			};
		}

		if (a_evidence.exterior &&
			a_evidence.breathablePlanetAtmosphere.has_value()) {
			return {
				*a_evidence.breathablePlanetAtmosphere ?
					EnvironmentClass::kBreathable :
					EnvironmentClass::kExposed,
				EnvironmentSource::kPlanetAtmosphere
			};
		}

		if (a_evidence.vanillaBreathablePolicy) {
			return {
				EnvironmentClass::kBreathable,
				EnvironmentSource::kVanillaPolicy
			};
		}

		return {};
	}
}
