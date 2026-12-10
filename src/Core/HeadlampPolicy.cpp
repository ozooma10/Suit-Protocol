#include "Core/HeadlampPolicy.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace SuitProtocol
{
    HeadlampCommand HeadlampPolicy::OnUnsealStart(bool currentLightOn) noexcept
    {
        m_restoreAt.reset();

        if (currentLightOn) {
            m_rememberedLightOn = true;
            m_suppressedByProtocol = true;
            m_observedOffSinceSuppress = false;
            m_faceLightSuppressed = true;
            return { .setHeadlampOn = false, .setFaceLightOn = false };
        }

        // Preserve remembered state when a rapid re-unseal interrupts the post-seal
        // boot-up window before the 150 ms timer has turned the headlamp back ON.
        if (m_rememberedLightOn && m_suppressedByProtocol) {
            m_observedOffSinceSuppress = true;
            const bool suppressFace = !m_faceLightSuppressed;
            m_faceLightSuppressed = true;
            return { .setFaceLightOn = suppressFace ? std::optional{ false } : std::nullopt };
        }

        m_rememberedLightOn = false;
        m_suppressedByProtocol = false;
        m_observedOffSinceSuppress = false;
        const bool suppressFace = !m_faceLightSuppressed;
        m_faceLightSuppressed = true;
        return { .setFaceLightOn = suppressFace ? std::optional{ false } : std::nullopt };
    }

    void HeadlampPolicy::ConfirmSuppressedOff() noexcept
    {
        if (m_suppressedByProtocol) {
            m_observedOffSinceSuppress = true;
        }
    }

    HeadlampCommand HeadlampPolicy::OnUnsealAbortedStayedSealed(bool currentLightOn) noexcept
    {
        ObserveLightState(currentLightOn);
        m_restoreAt.reset();

        const bool restoreLamp = m_rememberedLightOn && m_suppressedByProtocol && !currentLightOn;
        const bool restoreFace = std::exchange(m_faceLightSuppressed, false) || restoreLamp;
        m_rememberedLightOn = false;
        m_suppressedByProtocol = false;
        m_observedOffSinceSuppress = false;

        return {
            .setHeadlampOn = restoreLamp ? std::optional{ true } : std::nullopt,
            .setFaceLightOn = restoreFace ? std::optional{ true } : std::nullopt
        };
    }

    HeadlampCommand HeadlampPolicy::ArmSealRestore(double nowSeconds) noexcept
    {
        if (m_rememberedLightOn && m_suppressedByProtocol) {
            if (!m_restoreAt) {
                const double delay = std::isfinite(m_config.postSealBootDelaySeconds)
                    ? std::max(0.0, m_config.postSealBootDelaySeconds)
                    : 0.15;
                m_restoreAt = nowSeconds + delay;
            }
            return {};
        }

        if (std::exchange(m_faceLightSuppressed, false)) {
            return { .setFaceLightOn = true };
        }
        return {};
    }

    HeadlampCommand HeadlampPolicy::OnSealSettled(double nowSeconds) noexcept
    {
        return ArmSealRestore(nowSeconds);
    }

    HeadlampCommand HeadlampPolicy::OnSealFinished(double nowSeconds) noexcept
    {
        return ArmSealRestore(nowSeconds);
    }

    void HeadlampPolicy::ObserveLightState(bool currentLightOn) noexcept
    {
        if (!m_suppressedByProtocol) return;
        if (!currentLightOn) {
            m_observedOffSinceSuppress = true;
            return;
        }
        if (m_observedOffSinceSuppress) {
            // The player (or an external system) manually turned the headlamp back ON.
            // Yield immediately so Suit Protocol never fights user intent.
            Reset();
        }
    }

    HeadlampCommand HeadlampPolicy::Tick(double nowSeconds, bool helmetOnHead, bool currentLightOn) noexcept
    {
        ObserveLightState(currentLightOn);

        if (!m_restoreAt) return {};
        if (!helmetOnHead) {
            m_restoreAt.reset();
            return {};
        }
        if (nowSeconds < *m_restoreAt) return {};

        m_restoreAt.reset();
        const bool restoreLamp = m_rememberedLightOn && m_suppressedByProtocol && !currentLightOn;
        const bool restoreFace = std::exchange(m_faceLightSuppressed, false) || restoreLamp;
        m_rememberedLightOn = false;
        m_suppressedByProtocol = false;
        m_observedOffSinceSuppress = false;

        return {
            .setHeadlampOn = restoreLamp ? std::optional{ true } : std::nullopt,
            .setFaceLightOn = restoreFace ? std::optional{ true } : std::nullopt
        };
    }

    void HeadlampPolicy::Reset() noexcept
    {
        m_rememberedLightOn = false;
        m_suppressedByProtocol = false;
        m_observedOffSinceSuppress = false;
        m_faceLightSuppressed = false;
        m_restoreAt.reset();
    }
}
