#pragma once

#include "Core/Types.h"

#include <algorithm>

namespace SuitProtocol
{
    // Thresholds for recognizing a departure. Aim nominates a door and the
    // approach confirms the intent; neither alone starts anything. A player
    // standing still never gives up distance, and a door passed in a corridor
    // is not under the reticle. The caller supplies the nomination radius.
    struct DepartureThresholds
    {
        // How long the door must stay nominated before the intent can arm.
        double dwellSeconds{ 1.0 };
        // Net distance the player must give up since the door was nominated,
        // measured from the farthest point of this approach.
        float approachMetres{ 1.0F };
        // How close the player must be at the moment the intent arms.
        float triggerMetres{ 3.0F };
        // Aim may flicker off a doorway without abandoning it.
        double aimGraceSeconds{ 1.0 };
    };

    // A door the player is walking at starts a read-only destination query.
    // Tokens survive resets so a late Papyrus reply cannot cross a load or aim
    // change. Arming is one-way for as long as the nomination lasts: once the
    // approach has been recognized, backing off a step does not withdraw it,
    // and the aim grace alone governs release.
    class DepartureIntent
    {
    public:
        explicit DepartureIntent(DepartureThresholds thresholds = {}) : m_thresholds(thresholds) {}

        void Reset()
        {
            m_cell = m_door = m_destination = 0;
            m_pending = 0;
            m_reported = false;
            m_armed = false;
            m_nominatedMetres = 0.0F;
            m_environment = EnvironmentClass::Unknown;
            m_activatedUntil = m_validUntil = m_nextPoll = 0;
        }

        void Observe(std::uint32_t cell, std::uint32_t door, float metres, double now)
        {
            if (!cell || cell != m_cell) Reset();
            if (!cell) return;
            if (m_door && now < m_activatedUntil) return;
            if (!door && m_door && now - m_lastSeen < m_thresholds.aimGraceSeconds) return;
            if (door != m_door) {
                Reset();
                m_cell = cell;
                m_door = door;
                m_since = now;
                m_nominatedMetres = metres;
            }
            if (!door) return;
            m_lastSeen = now;
            // Measure closing from the farthest point seen, so drifting out and
            // returning still reads as one approach instead of cancelling it.
            m_nominatedMetres = std::max(m_nominatedMetres, metres);
            if (!m_armed && now - m_since >= m_thresholds.dwellSeconds &&
                m_nominatedMetres - metres >= m_thresholds.approachMetres && metres <= m_thresholds.triggerMetres) {
                m_armed = true;
            }
        }

        std::optional<std::int32_t> Poll(double now)
        {
            if (!m_armed || !m_door || now < m_nextPoll || (m_pending && now < m_deadline) ||
                now < m_activatedUntil) return {};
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
            return m_armed && m_door && m_environment == EnvironmentClass::Exposed &&
                (now < m_activatedUntil ||
                    (now < m_validUntil && now - m_lastSeen < m_thresholds.aimGraceSeconds));
        }
        std::uint32_t Cell() const { return m_cell; }
        std::uint32_t Door() const { return m_door; }
        std::uint32_t Destination() const { return m_destination; }
        bool Reported() const { return m_reported; }
        bool Armed() const { return m_armed; }

    private:
        DepartureThresholds m_thresholds;
        std::uint32_t m_cell{}, m_door{}, m_destination{};
        std::int32_t m_sequence{}, m_pending{};
        double m_since{}, m_lastSeen{}, m_deadline{}, m_nextPoll{}, m_validUntil{}, m_activatedUntil{};
        float m_nominatedMetres{};
        EnvironmentClass m_environment{ EnvironmentClass::Unknown };
        bool m_reported{};
        bool m_armed{};
    };
}
