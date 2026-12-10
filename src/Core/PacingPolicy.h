#pragma once

#include <cstddef>
#include <cstdint>

namespace SuitProtocol
{
    // Deterministic [0, 1] hash mixer for organic companion stagger variance.
    double DeterministicUnitDouble(std::uint64_t seedA, std::uint64_t seedB) noexcept;

    // Proximity-rank organic stagger delay in seconds:
    // rank 0: [0.85, 1.55], rank 1: [1.65, 2.35], rank 2+: [2.40, 3.20] (capped).
    double CompanionStaggerDelaySeconds(std::size_t rank, std::uint32_t actorID, std::uint64_t eventSeq) noexcept;
    // Manual-mode companion follow delay in seconds:
    // rank 0: [0.35, 0.90], rank 1: [0.95, 1.50], rank 2+: [1.55, 2.20] (capped).
    double ManualFollowDelaySeconds(std::size_t rank, std::uint32_t actorID, std::uint64_t eventSeq) noexcept;
}
