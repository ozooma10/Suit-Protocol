#pragma once

namespace SuitProtocol
{
    struct HelmetCandidate
    {
        bool hasHelmet{};
        bool hasBody{};
        bool hasGroundModel{};
        bool isSuitContainer{};
        bool hasWornModel{};
    };

    inline constexpr int kMaxHelmetCandidateRank = 3;
    inline constexpr int kMaxSpacesuitBodyCandidateRank = 3;

    // Rank equipped armor candidates for helmet resolution. Higher rank wins;
    // ties preserve the first equipped item seen. Real integrated suits
    // (Starborn, Apollo, powered rigs) occupy the helmet slot so no standalone
    // helmet can coexist with them; any standalone helmet therefore beats a
    // dual-keyword (body+helmet) overlay or atmospheric shield item.
    constexpr int HelmetCandidateRank(const HelmetCandidate& candidate) noexcept
    {
        if (!candidate.hasHelmet) return -1;
        if (candidate.hasBody) return 0;
        if (candidate.hasGroundModel && !candidate.isSuitContainer) {
            return candidate.hasWornModel ? kMaxHelmetCandidateRank : 2;
        }
        return 1;
    }

    constexpr bool IsIntegratedHelmetRank(int rank) noexcept
    {
        return rank == 0;
    }

    struct SpacesuitBodyCandidate
    {
        bool hasBody{};
        bool hasHelmet{};
        bool hasWornModel{};
    };

    // Prefer a standalone spacesuit body with worn geometry over a dual-keyword
    // overlay/shield item or integrated suit when measuring hip clearance.
    constexpr int SpacesuitBodyCandidateRank(const SpacesuitBodyCandidate& candidate) noexcept
    {
        if (!candidate.hasBody) return -1;
        if (!candidate.hasHelmet) return candidate.hasWornModel ? kMaxSpacesuitBodyCandidateRank : 2;
        return candidate.hasWornModel ? 1 : 0;
    }
}
