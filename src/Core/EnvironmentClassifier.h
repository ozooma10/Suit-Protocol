#pragma once

#include "Core/Types.h"

#include <optional>

namespace SuitProtocol
{
    enum class EnvironmentSource : std::uint8_t
    {
        Unknown,
        Explicit,
        NotSealedKeyword,
        PlanetAtmosphere,
        VanillaPolicy,
        AirlockInterior
    };

    struct EnvironmentEvidence
    {
        std::optional<EnvironmentClass> explicitReport;
        bool notSealedEnvironment{};
        bool exterior{};
        std::optional<bool> breathablePlanetAtmosphere;
        bool vanillaBreathablePolicy{};
        bool sealedAirlockInterior{};
    };

    struct EnvironmentClassification
    {
        EnvironmentClass environment{ EnvironmentClass::Unknown };
        EnvironmentSource source{ EnvironmentSource::Unknown };

        bool operator==(const EnvironmentClassification&) const = default;
    };

    // A vanilla airlock interior with confirmed helmet safety is a sealed
    // pocket even when its exterior cell/location has no breathable atmosphere.
    constexpr EnvironmentClassification ClassifyEnvironment(const EnvironmentEvidence& evidence)
    {
        if (evidence.explicitReport && *evidence.explicitReport != EnvironmentClass::Unknown) {
            return { *evidence.explicitReport, EnvironmentSource::Explicit };
        }
        if (evidence.sealedAirlockInterior) return { EnvironmentClass::Breathable, EnvironmentSource::AirlockInterior };
        if (evidence.notSealedEnvironment) return { EnvironmentClass::Exposed, EnvironmentSource::NotSealedKeyword };
        if (evidence.exterior && evidence.breathablePlanetAtmosphere) {
            const auto environment = *evidence.breathablePlanetAtmosphere ? EnvironmentClass::Breathable : EnvironmentClass::Exposed;
            return { environment, EnvironmentSource::PlanetAtmosphere };
        }
        if (evidence.vanillaBreathablePolicy) return { EnvironmentClass::Breathable, EnvironmentSource::VanillaPolicy };
        return {};
    }
}
