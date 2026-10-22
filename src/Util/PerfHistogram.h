#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace SuitProtocol
{
    // Private-build latency distribution. Fixed storage, no allocations or
    // wrapped samples. Percentiles are upper bounds (bins grow by ~9.1%).
    class PerfHistogram
    {
    public:
        void Record(double ms)
        {
            if (!std::isfinite(ms) || ms < 0) return;
            const auto bin = std::lower_bound(kBounds.begin(), kBounds.end(), ms) - kBounds.begin();
            ++m_bins[bin];
            ++m_count;
            m_max = std::max(m_max, ms);
        }
        std::uint64_t Count() const { return m_count; }
        std::uint64_t Overflow() const { return m_bins.back(); }
        double UpperPercentile(double fraction) const
        {
            if (!m_count) return 0;
            const auto rank = std::max<std::uint64_t>(1, static_cast<std::uint64_t>(std::ceil(std::clamp(fraction, 0.0, 1.0) * m_count)));
            std::uint64_t seen{};
            for (std::size_t i = 0; i < m_bins.size(); ++i) {
                seen += m_bins[i];
                if (seen >= rank) return i < kBounds.size() ? kBounds[i] : m_max;
            }
            return m_max;
        }
    private:
        static constexpr auto kBounds = [] {
            std::array<double, 160> bounds{};
            double value = 0.000125; // 125 ns; final bound is about 120 ms.
            for (auto& bound : bounds) { bound = value; value *= 1.0905077326652577; }
            return bounds;
        }();
        std::array<std::uint64_t, kBounds.size() + 1> m_bins{};
        std::uint64_t m_count{};
        double m_max{};
    };
}
