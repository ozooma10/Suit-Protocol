#include "Core/MotionDeferralTracker.h"

#include <cmath>
#include <utility>

namespace SuitProtocol
{
    void MotionDeferralTracker::Observe(double nowSeconds, const std::array<float, 3>& position, std::uint32_t cellFormID)
    {
        const double elapsed = nowSeconds - m_anchorTime;
        const bool sampled = m_haveAnchor && cellFormID == m_anchorCell && elapsed > 0.0 && elapsed <= m_thresholds.maxSampleGapSeconds;
        if (sampled && elapsed < m_thresholds.sampleIntervalSeconds) return;

        const auto anchor = std::exchange(m_anchor, position);
        m_haveAnchor = true;
        m_anchorTime = nowSeconds;
        m_anchorCell = cellFormID;
        m_horizontalSpeed = m_verticalSpeed = 0.0;
        // A new cell, a pause, or a stalled frame drain says nothing about movement.
        if (!sampled) return;

        const double dx = static_cast<double>(position[0]) - anchor[0];
        const double dy = static_cast<double>(position[1]) - anchor[1];
        const double horizontal = std::sqrt(dx * dx + dy * dy) / elapsed;
        const double vertical = (static_cast<double>(position[2]) - anchor[2]) / elapsed;
        if (horizontal > m_thresholds.teleportSpeed || std::fabs(vertical) > m_thresholds.teleportSpeed) return;

        m_horizontalSpeed = horizontal;
        m_verticalSpeed = vertical;
        if (horizontal >= m_thresholds.sprintSpeed) m_lastSprintAt = nowSeconds;
        if (std::fabs(vertical) >= m_thresholds.airborneSpeed) m_lastAirborneAt = nowSeconds;
    }

    void MotionDeferralTracker::Reset() noexcept
    {
        m_haveAnchor = false;
        m_horizontalSpeed = 0.0;
        m_verticalSpeed = 0.0;
        m_lastSprintAt = -1.0e9;
        m_lastAirborneAt = -1.0e9;
    }

    DeferralReason MotionDeferralTracker::Deferral(double nowSeconds) const noexcept
    {
        if (nowSeconds - m_lastAirborneAt < m_thresholds.airborneLatchSeconds) return DeferralReason::Airborne;
        if (nowSeconds - m_lastSprintAt < m_thresholds.sprintLatchSeconds) return DeferralReason::Sprinting;
        return DeferralReason::None;
    }
}
