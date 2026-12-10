#include "Core/CollarVaporEffect.h"

#include <algorithm>
#include <cmath>

namespace SuitProtocol
{
    namespace
    {
        float SmoothStep(float x) noexcept
        {
            const float u = std::clamp(x, 0.0F, 1.0F);
            return u * u * (3.0F - 2.0F * u);
        }
    } // namespace

    void CollarVaporEffect::ObserveEnvironment(double nowSeconds, bool exposed, bool airlockActive) noexcept
    {
        if (!std::isfinite(nowSeconds)) return;
        if (exposed || airlockActive) {
            m_lastExposedAt = nowSeconds;
        }
    }

    bool CollarVaporEffect::CanTrigger(double nowSeconds) const noexcept
    {
        if (!m_lastExposedAt || !std::isfinite(nowSeconds)) return false;
        const double elapsedSinceExposure = nowSeconds - *m_lastExposedAt;
        const double window = std::isfinite(m_config.recentExposureWindowSeconds)
            ? std::max(0.0, m_config.recentExposureWindowSeconds)
            : 45.0;
        return elapsedSinceExposure >= 0.0 && elapsedSinceExposure <= window;
    }

    bool CollarVaporEffect::TryTrigger(double nowSeconds) noexcept
    {
        if (!CanTrigger(nowSeconds)) return false;
        // Consume the exposure token so subsequent casual indoor toggles do not re-trigger.
        m_lastExposedAt.reset();
        m_active = true;
        m_startedAt = nowSeconds;
        return true;
    }

    CollarVaporSample CollarVaporEffect::Evaluate(double nowSeconds) noexcept
    {
        if (!m_active) {
            return {
                .active = false,
                .progress = 0.0F,
                .scale = m_config.startScale,
                .upwardDrift = 0.0F,
                .opacity = 0.0F
            };
        }

        const float total = m_config.totalDurationSeconds > 0.0F ? m_config.totalDurationSeconds : 0.60F;
        const float fadeIn = std::clamp(m_config.fadeInSeconds, 0.0F, total);
        const float peak = std::clamp(m_config.peakOpacity, 0.0F, 1.0F);
        const float elapsed = std::isfinite(nowSeconds) ? std::max(0.0F, static_cast<float>(nowSeconds - m_startedAt)) : total;

        if (elapsed >= total) {
            m_active = false;
            return {
                .active = false,
                .progress = 1.0F,
                .scale = m_config.endScale,
                .upwardDrift = m_config.maxUpwardDriftMeters,
                .opacity = 0.0F
            };
        }

        const float progress = std::clamp(elapsed / total, 0.0F, 1.0F);
        const float inv = 1.0F - progress;

        // Fast initial radial depressurization burst decelerating smoothly into ambient air.
        const float radialEase = 1.0F - inv * inv * inv;
        const float scale = std::lerp(m_config.startScale, m_config.endScale, radialEase);

        // Gentle upward buoyancy drift along the neck up-axis.
        const float buoyancyEase = 1.0F - inv * inv;
        const float upwardDrift = m_config.maxUpwardDriftMeters * buoyancyEase;

        // Perceptual opacity envelope: crisp 50 ms appear -> smooth 330 ms dissipation.
        float opacity = 0.0F;
        if (fadeIn > 0.0F && elapsed <= fadeIn) {
            opacity = peak * SmoothStep(elapsed / fadeIn);
        } else {
            const float fadeOutSpan = std::max(1e-5F, total - fadeIn);
            const float decay = std::clamp((elapsed - fadeIn) / fadeOutSpan, 0.0F, 1.0F);
            const float rem = 1.0F - decay;
            opacity = peak * rem * rem;
        }

        return {
            .active = true,
            .progress = progress,
            .scale = std::clamp(scale, std::min(m_config.startScale, m_config.endScale),
                                std::max(m_config.startScale, m_config.endScale)),
            .upwardDrift = std::clamp(upwardDrift, 0.0F, std::max(0.0F, m_config.maxUpwardDriftMeters)),
            .opacity = std::clamp(opacity, 0.0F, peak)
        };
    }

    void CollarVaporEffect::Cancel() noexcept
    {
        m_active = false;
    }

    void CollarVaporEffect::Reset() noexcept
    {
        m_active = false;
        m_lastExposedAt.reset();
        m_startedAt = 0.0;
    }
}
