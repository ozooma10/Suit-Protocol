#pragma once

#include "Core/Types.h"

namespace SuitProtocol
{
    // A short, deliberate reticle dwell starts a read-only destination query.
    // Tokens survive resets so a late Papyrus reply cannot cross a load or aim change.
    class DepartureIntent
    {
    public:
        void Reset()
        {
            m_cell = m_door = m_destination = 0;
            m_pending = 0;
            m_reported = false;
            m_environment = EnvironmentClass::Unknown;
            m_activatedUntil = m_validUntil = m_nextPoll = 0;
        }

        void Observe(std::uint32_t cell, std::uint32_t door, double now)
        {
            if (!cell || cell != m_cell) Reset();
            if (!cell) return;
            if (m_door && now < m_activatedUntil) return;
            if (!door && m_door && now - m_lastSeen < 1.0) return;
            if (door != m_door) {
                Reset();
                m_cell = cell;
                m_door = door;
                m_since = now;
            }
            if (door) m_lastSeen = now;
        }

        std::optional<std::int32_t> Poll(double now)
        {
            if (!m_door || now - m_since < 0.4 || now < m_nextPoll ||
                (m_pending && now < m_deadline) || now < m_activatedUntil) return {};
            m_sequence = m_sequence == 0x7FFFFFFF ? 1 : m_sequence + 1;
            m_pending = m_sequence;
            m_deadline = now + 2.0;
            m_nextPoll = now + 1.0;
            return m_pending;
        }

        bool Complete(std::int32_t token, std::uint32_t cell, std::uint32_t door,
            std::uint32_t destination, EnvironmentClass environment, double now)
        {
            if (!m_pending || token != m_pending || cell != m_cell || door != m_door || now >= m_deadline) return false;
            m_pending = 0;
            m_reported = true;
            m_destination = destination;
            m_environment = destination ? environment : EnvironmentClass::Unknown;
            m_validUntil = now + 2.5;
            return true;
        }

        void Activate(std::uint32_t cell, std::uint32_t door, double now)
        {
            // Repeated activation cannot extend an abandoned departure forever.
            if (cell == m_cell && door == m_door && Active(now) && m_activatedUntil == 0)
                m_activatedUntil = now + 30.0;
        }

        bool Active(double now) const
        {
            return m_door && m_environment == EnvironmentClass::Exposed &&
                (now < m_activatedUntil || (now < m_validUntil && now - m_lastSeen < 1.0));
        }
        std::uint32_t Cell() const { return m_cell; }
        std::uint32_t Door() const { return m_door; }
        std::uint32_t Destination() const { return m_destination; }
        bool Reported() const { return m_reported; }

    private:
        std::uint32_t m_cell{}, m_door{}, m_destination{};
        std::int32_t m_sequence{}, m_pending{};
        double m_since{}, m_lastSeen{}, m_deadline{}, m_nextPoll{}, m_validUntil{}, m_activatedUntil{};
        EnvironmentClass m_environment{ EnvironmentClass::Unknown };
        bool m_reported{};
    };
}
