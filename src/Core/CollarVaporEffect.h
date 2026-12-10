#pragma once

#include <optional>

namespace SuitProtocol
{
    struct CollarVaporConfig
    {
        // Moments over frequency: only trigger on unseal within this window of
        // confirmed exposed/vacuum/airlock conditions (never spam warm indoors).
        double recentExposureWindowSeconds{ 15.0 };
        float totalDurationSeconds{ 0.38F };
        float fadeInSeconds{ 0.05F };
        float peakOpacity{ 0.42F };
        float startScale{ 0.35F };
        float endScale{ 1.45F };
        float maxUpwardDriftMeters{ 0.08F };
    };

    struct CollarVaporSample
    {
        bool active{};
        float progress{};     // [0.0, 1.0]
        float scale{ 0.35F }; // [startScale, endScale]
        float upwardDrift{};  // [0.0, maxUpwardDriftMeters] along neck up-axis
        float opacity{};      // [0.0, peakOpacity], strictly 0.0F at start and end
    };

    // Pure-math controller for the collar condensation vapor micro-VFX.
    // Tracks recent confirmed exposure / airlock activity and evaluates the
    // ~0.38 s radial expansion, upward buoyancy drift, and perceptual opacity curve.
    class CollarVaporEffect
    {
    public:
        explicit CollarVaporEffect(CollarVaporConfig config = {}) : m_config(config) {}

        // Feed live environment observations once per gameplay tick.
        // exposed       = Starfield native helmet-required atmosphere (!CanHideHelmet()).
        // airlockActive = active vanilla airlock cycle for this actor.
        void ObserveEnvironment(double nowSeconds, bool exposed, bool airlockActive) noexcept;

        // Returns true when an unseal at nowSeconds falls within the recent exposure window.
        bool CanTrigger(double nowSeconds) const noexcept;

        // Attempts to trigger the condensation vapor puff at helmet detach.
        // Consumes the recent-exposure token so repeated indoor toggles never re-spam.
        bool TryTrigger(double nowSeconds) noexcept;

        // Evaluates the active micro-VFX transform/opacity parameters at nowSeconds.
        // Automatically completes when elapsed >= totalDurationSeconds (opacity == 0.0F).
        CollarVaporSample Evaluate(double nowSeconds) noexcept;

        // Cancels an active puff (e.g. interruption, re-seal, equipment/camera change)
        // without erasing recent exposure history.
        void Cancel() noexcept;

        // Full reset for world replacement / save load / actor teardown.
        void Reset() noexcept;

        bool Active() const noexcept { return m_active; }
        std::optional<double> LastExposedAt() const noexcept { return m_lastExposedAt; }
        const CollarVaporConfig& Config() const noexcept { return m_config; }

    private:
        CollarVaporConfig m_config;
        std::optional<double> m_lastExposedAt;
        bool m_active{};
        double m_startedAt{};
    };
}
