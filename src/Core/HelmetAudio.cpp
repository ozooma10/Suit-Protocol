#include "Core/HelmetAudio.h"

#include <cmath>

namespace SuitProtocol
{
    ExposureAudioTracker::ExposureAudioTracker(double windowSeconds) noexcept :
        m_windowSeconds(std::isfinite(windowSeconds) && windowSeconds > 0.0 ? windowSeconds : kDefaultWindowSeconds)
    {}

    void ExposureAudioTracker::Observe(double nowSeconds, bool breathable, bool airlockActive) noexcept
    {
        if (!std::isfinite(nowSeconds)) return;
        if (!breathable || airlockActive) {
            m_lastExposedAt = nowSeconds;
            m_hasExposure = true;
            m_equalizedSinceExposure = false;
        }
    }

    bool ExposureAudioTracker::WasRecentlyExposed(double nowSeconds) const noexcept
    {
        if (!m_hasExposure || m_equalizedSinceExposure || !std::isfinite(nowSeconds)) return false;
        const double elapsed = nowSeconds - m_lastExposedAt;
        return elapsed >= 0.0 && elapsed <= m_windowSeconds;
    }

    bool ExposureAudioTracker::ConsumeUnsealPressureState(double nowSeconds) noexcept
    {
        const bool exposed = WasRecentlyExposed(nowSeconds);
        if (exposed) m_equalizedSinceExposure = true;
        return exposed;
    }

    void ExposureAudioTracker::Reset() noexcept
    {
        m_lastExposedAt = -1.0;
        m_hasExposure = false;
        m_equalizedSinceExposure = false;
    }
} // namespace SuitProtocol
