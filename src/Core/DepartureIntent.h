#pragma once

#include "Core/Types.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace SuitProtocol
{
    // Nearby doors are nominated without using camera or reticle direction.
    // Sustained movement into the doorway confirms an approach.
    struct DepartureThresholds
    {
        // Require a continuous approach, not elapsed time standing nearby.
        double dwellSeconds{ 1.0 };
        float approachMetres{ 1.0F };
        // How close the player must be at the moment the intent arms.
        float triggerMetres{ 3.0F };
        // Small steps near the exit are harmless; walking away withdraws it.
        float retreatMetres{ 1.5F };
        double missingDoorGraceSeconds{ 1.0 };
        // The projected horizontal path must enter the doorway, not pass it.
        float maxMissMetres{ 0.75F };
        float minimumHeadingCosine{ 0.8F };
        float minimumStepMetres{ 0.02F };
        double maxSampleGapSeconds{ 0.75 };
    };

    // A door the player is walking at starts a read-only destination query.
    // Tokens survive resets so a late Papyrus reply cannot cross a load, a
    // different exit, or an abandoned approach to the same door.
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
            m_closingMetres = 0.0F;
            m_closestMetres = 0.0F;
            m_approachSince = -1.0;
            m_environment = EnvironmentClass::Unknown;
            m_activatedUntil = m_validUntil = m_nextPoll = 0;
        }

        // World-space vector from player to door. Camera/body yaw is unused.
        void Observe(std::uint32_t cell, std::uint32_t door, const std::array<float, 3>& toDoor, double now)
        {
            if (!cell || cell != m_cell) Reset();
            if (!cell) return;
            m_cell = cell; // Retain identity even when this cell has no nearby door.
            if (m_door && now < m_activatedUntil) return;
            if (!door && m_door && now - m_lastSeen < m_thresholds.missingDoorGraceSeconds) return;
            const float metres = std::hypot(toDoor[0], toDoor[1], toDoor[2]);
            if (door == m_door && m_armed && metres - m_closestMetres >= m_thresholds.retreatMetres) Reset();
            if (door != m_door) {
                Nominate(cell, door, toDoor, now);
                return;
            }
            if (!door) return;
            const auto elapsed = now - m_lastSeen;
            if (elapsed <= 0.0) return;
            if (elapsed > m_thresholds.maxSampleGapSeconds) {
                Nominate(cell, door, toDoor, now);
                return;
            }
            const auto previousAt = m_lastSeen;
            const auto previousMetres = std::hypot(m_previousOffset[0], m_previousOffset[1], m_previousOffset[2]);
            const auto dx = m_previousOffset[0] - toDoor[0], dy = m_previousOffset[1] - toDoor[1];
            const auto step = std::hypot(dx, dy);
            m_previousOffset = toDoor;
            m_lastSeen = now;
            if (step < m_thresholds.minimumStepMetres) {
                // Stopping can preserve an earned approach, but cannot earn one.
                if (!m_armed) { m_approachSince = -1.0; m_closingMetres = 0.0F; }
                return;
            }
            const auto horizontalRange = std::hypot(toDoor[0], toDoor[1]);
            const auto projection = dx * toDoor[0] + dy * toDoor[1];
            const auto miss = std::abs(dx * toDoor[1] - dy * toDoor[0]) / step;
            const auto minimumProjection = m_thresholds.minimumHeadingCosine * step * horizontalRange;
            const bool directed = horizontalRange > 0.0F && projection >= minimumProjection &&
                miss <= m_thresholds.maxMissMetres && metres < previousMetres;
            if (!directed) {
                // Keep the existing tolerance for a small step straight back.
                // A sideways turn withdraws immediately, including pending LOS.
                if (m_armed && projection < -minimumProjection && miss <= m_thresholds.maxMissMetres) return;
                Nominate(cell, door, toDoor, now);
                return;
            }
            if (m_approachSince < 0.0) m_approachSince = previousAt;
            m_closingMetres += previousMetres - metres;
            if (!m_armed && now - m_approachSince >= m_thresholds.dwellSeconds &&
                m_closingMetres >= m_thresholds.approachMetres && metres <= m_thresholds.triggerMetres) {
                m_armed = true;
                m_closestMetres = metres;
            }
            if (m_armed) m_closestMetres = std::min(m_closestMetres, metres);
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
            if (cell == m_cell && door == m_door && Active(now) && m_activatedUntil == 0) {
                m_activatedUntil = now + 30.0;
                // Retire a pre-activation ray still in flight. Once travel
                // starts, closing/unloading door geometry cannot revoke the
                // confirmed hold. Cell changes, resets and the timeout still can.
                m_pending = 0;
            }
        }

        bool Active(double now) const
        {
            return m_armed && m_door && m_environment == EnvironmentClass::Exposed &&
                (now < m_activatedUntil ||
                    (now < m_validUntil && now - m_lastSeen < m_thresholds.missingDoorGraceSeconds));
        }
        std::uint32_t Cell() const { return m_cell; }
        std::uint32_t Door() const { return m_door; }
        std::uint32_t Destination() const { return m_destination; }
        bool Reported() const { return m_reported; }
        bool Armed() const { return m_armed; }

    private:
        void Nominate(std::uint32_t cell, std::uint32_t door, const std::array<float, 3>& toDoor, double now)
        {
            Reset();
            m_cell = cell;
            m_door = door;
            m_previousOffset = toDoor;
            m_lastSeen = now;
        }

        DepartureThresholds m_thresholds;
        std::uint32_t m_cell{}, m_door{}, m_destination{};
        std::int32_t m_sequence{}, m_pending{};
        double m_lastSeen{}, m_deadline{}, m_nextPoll{}, m_validUntil{}, m_activatedUntil{};
        double m_approachSince{ -1.0 };
        std::array<float, 3> m_previousOffset{};
        float m_closingMetres{}, m_closestMetres{};
        EnvironmentClass m_environment{ EnvironmentClass::Unknown };
        bool m_reported{};
        bool m_armed{};
    };
}
