#include "Core/PacingPolicy.h"

namespace SuitProtocol
{
    namespace
    {
        std::uint64_t SplitMix64(std::uint64_t x) noexcept
        {
            x += 0x9E3779B97F4A7C15ULL;
            x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ULL;
            x = (x ^ (x >> 27)) * 0x94D049BB133111EBULL;
            return x ^ (x >> 31);
        }
    }

    double DeterministicUnitDouble(std::uint64_t seedA, std::uint64_t seedB) noexcept
    {
        const std::uint64_t mixed = SplitMix64(seedA ^ SplitMix64(seedB + 0xA0761D6478BD642FULL));
        // Top 53 bits -> uniform double in [0.0, 1.0].
        return static_cast<double>(mixed >> 11) * (1.0 / static_cast<double>((1ULL << 53) - 1ULL));
    }

    double CompanionStaggerDelaySeconds(std::size_t rank, std::uint32_t actorID, std::uint64_t eventSeq) noexcept
    {
        double minSec{};
        double maxSec{};
        if (rank == 0) {
            minSec = 0.85;
            maxSec = 1.55;
        } else if (rank == 1) {
            minSec = 1.65;
            maxSec = 2.35;
        } else if (rank == 2) {
            minSec = 2.40;
            maxSec = 2.85;
        } else if (rank == 3) {
            minSec = 2.60;
            maxSec = 3.05;
        } else {
            minSec = 2.75;
            maxSec = 3.20;
        }
        const double u = DeterministicUnitDouble(
            (static_cast<std::uint64_t>(actorID) << 16) ^ static_cast<std::uint64_t>(rank),
            eventSeq + 0x243F6A8885A308D3ULL);
        return minSec + (maxSec - minSec) * u;
    }

    double ManualFollowDelaySeconds(std::size_t rank, std::uint32_t actorID, std::uint64_t eventSeq) noexcept
    {
        double minSec{};
        double maxSec{};
        if (rank == 0) {
            minSec = 0.35;
            maxSec = 0.90;
        } else if (rank == 1) {
            minSec = 0.95;
            maxSec = 1.50;
        } else {
            minSec = 1.55;
            maxSec = 2.20;
        }
        const double u = DeterministicUnitDouble(
            (static_cast<std::uint64_t>(actorID) << 16) ^ static_cast<std::uint64_t>(rank),
            eventSeq + 0x13198A2E03707344ULL);
        return minSec + (maxSec - minSec) * u;
    }
}
