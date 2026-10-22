#include "Core/HelmetPulse.h"

#include <algorithm>
#include <cmath>

namespace SuitProtocol
{
    void HelmetPulse::Stop()
    {
        if (m_active) m_output.Stop();
        m_active = false;
    }

    void HelmetPulse::Present(bool sealed, PresentationChange change)
    {
        if (change == PresentationChange::Maintain) return;
        const auto previous = m_sealed;
        m_sealed = sealed;
        if (change == PresentationChange::Adopt || !previous) {
            Stop();
            return;
        }
        if (*previous == sealed) return;
        Stop();
        if (!m_available) return;
        m_start = m_now;
        m_duration = sealed ? 0.35 : 0.28;
        m_peak = sealed ? kMaximumStrength : 0.14F;
        m_active = m_output.Start(m_peak);
    }

    void HelmetPulse::Tick(double now, bool available)
    {
        available = available && std::isfinite(now) && now >= m_now;
        m_now = std::isfinite(now) ? now : 0.0;
        m_available = available;
        if (!available) { Stop(); return; }
        if (!m_active) return;
        // Give the contact a few full-strength frames before easing away.
        // Immediate decay made the original short pulse imperceptible in play.
        constexpr double hold = 0.06;
        const double t = std::clamp((now - m_start - hold) / (m_duration - hold), 0.0, 1.0);
        if (t >= 1.0) { Stop(); return; }
        m_output.SetStrength(m_peak * static_cast<float>(1.0 - t * t * (3.0 - 2.0 * t)));
    }

    void HelmetPulse::Reset()
    {
        Stop();
        m_sealed.reset();
        m_available = false;
        m_now = m_start = m_duration = 0.0;
    }
}
