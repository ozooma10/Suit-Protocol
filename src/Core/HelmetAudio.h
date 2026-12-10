#pragma once

namespace SuitProtocol
{
    // Tracks recent vacuum / exposed-atmosphere / airlock transitions so unsealing
    // immediately after leaving vacuum reports an active pressure differential
    // (driving exposure-aware unseal haptics), while casual unsealing in warm
    // breathable air reports an equalized gasket break.
    class ExposureAudioTracker
    {
    public:
        static constexpr double kDefaultWindowSeconds = 45.0;

        explicit ExposureAudioTracker(double windowSeconds = kDefaultWindowSeconds) noexcept;

        void Observe(double nowSeconds, bool breathable, bool airlockActive) noexcept;
        [[nodiscard]] bool WasRecentlyExposed(double nowSeconds) const noexcept;
        // Returns true if the suit currently has a recent un-equalized exposure differential
        // and consumes it so subsequent casual unseals in the same breathable room report equalized.
        [[nodiscard]] bool ConsumeUnsealPressureState(double nowSeconds) noexcept;
        void Reset() noexcept;

    private:
        double m_windowSeconds{ kDefaultWindowSeconds };
        double m_lastExposedAt{ -1.0 };
        bool m_hasExposure{};
        bool m_equalizedSinceExposure{};
    };
} // namespace SuitProtocol
