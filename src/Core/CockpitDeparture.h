#pragma once

#include "Core/Types.h"
#include <cmath>

namespace SuitProtocol
{
    // Immutable scalar evidence copied by the Exit Ship callback. The frame
    // drain publishes it only while the player is seated in the takeoff menu.
    struct CockpitDeparture
    {
        std::uint32_t source{}, ship{}, marker{}, destination{};
        EnvironmentClass environment{ EnvironmentClass::Unknown };
        double sampledAt{};

        bool Accept(double receivedAt, double now, std::uint32_t currentCell, EnvironmentClass currentEnvironment) const
        {
            if (!source || !ship || !marker || !destination || !currentCell || environment != EnvironmentClass::Exposed ||
                !std::isfinite(sampledAt) || !std::isfinite(receivedAt) || !std::isfinite(now) ||
                receivedAt < sampledAt || receivedAt - sampledAt > 0.5 || now < receivedAt || now - receivedAt > 5.0) return false;
            // Native travel can finish before the next frame. In that case,
            // require fresh exposure at arrival; a safe/unknown arrival cannot
            // inherit the departed cabin's prediction.
            return currentCell == source || currentEnvironment == EnvironmentClass::Exposed;
        }
    };
}
