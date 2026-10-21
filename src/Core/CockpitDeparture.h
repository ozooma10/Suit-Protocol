#pragma once

#include "Core/Types.h"
#include "Core/FollowerDiscovery.h"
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

    // Record a bounded arrival opportunity for an owned companion from the
    // departed cabin. A delayed roster may refresh inside that window, but
    // only a freshly confirmed follower arriving in exposure may consume it.
    class CompanionCockpitArrival
    {
    public:
        void Arm(std::uint32_t source, std::uint32_t previousCell, bool owned, double now)
        {
            if (!source || source != previousCell || !owned || !std::isfinite(now)) return;
            if (m_source && now <= m_until) return;
            m_source = source;
            m_until = now + 5.0;
        }

        bool Consume(std::uint32_t cell, EnvironmentClass environment, double now, FollowerState follower)
        {
            if (!m_source) return false;
            if (!std::isfinite(now) || now > m_until || now < m_until - 5.0) { Reset(); return false; }
            // Unavailability pauses observation, never the deadline. Confirmed
            // waiting, dismissal or replacement permanently withdraws this exit.
            if (follower == FollowerState::Unavailable) return false;
            if (follower != FollowerState::Following) { Reset(); return false; }
            if (!cell || cell == m_source || environment == EnvironmentClass::Unknown) return false;
            Reset();
            return environment == EnvironmentClass::Exposed;
        }

        void Reset() { m_source = 0; }

    private:
        std::uint32_t m_source{};
        double m_until{};
    };
}
