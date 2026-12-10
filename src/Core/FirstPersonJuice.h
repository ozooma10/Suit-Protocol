#pragma once

#include "Core/HelmetVariation.h"

#include <optional>
#include <string_view>

namespace SuitProtocol::FirstPerson
{
    inline constexpr float kFps = 30.0F;

    // Asymmetric 1P brow-sweep near-plane alpha ramp durations.
    inline constexpr float kBrowSweepFadeOutSeconds = 0.28F;
    inline constexpr float kBrowSweepFadeInSeconds = 0.32F;

    // Quintic C2 Hermite smootherstep on [0, 1].
    float SmootherStep(float t) noexcept;

    // Smooth 1P brow-sweep alpha curves shaped symmetrically around distance to
    // the camera near-clip plane:
    //  - FadeIn  (0 -> 1): stays ghostly while rim clears near-plane, then blooms crisply.
    //  - FadeOut (1 -> 0): exact complement FadeIn(1 - t), feathers near-zero before near-clip slice.
    float EvaluateBrowSweepFadeIn(float t) noexcept;
    float EvaluateBrowSweepFadeOut(float t) noexcept;
    float EvaluateBrowSweepAlpha(float t, bool fadeIn, float fromAlpha) noexcept;

    struct PerspectiveHandoffRequest
    {
        std::string_view currentNode;
        float currentTimeSec{};
        bool toFirstPerson{};
        bool committed{};
        bool manualRequest{};
        bool beltClip{ true };
        HelmetEquip equipStyle{ HelmetEquip::Lin };
        // Optional explicit 3P target node override (e.g. stowed_to_head / heller / tucked).
        std::string_view explicitTargetNode{};
    };

    struct PerspectiveHandoffPlan
    {
        const char* targetNode{};
        float targetFrame{};
        float startTimeSec{};
        float blendInSec{};
        float normalizedProgress{};
        float remainingToCommitSec{};
        bool toFirstPerson{};
        bool missedHairFadeOut{};
        bool missedFirstPersonFadeOut{};
    };

    bool IsFirstPersonNode(std::string_view nodeId) noexcept;
    bool SupportsPerspectiveHandoffNode(std::string_view nodeId) noexcept;
    std::optional<PerspectiveHandoffPlan> PlanPerspectiveHandoff(const PerspectiveHandoffRequest& request) noexcept;
} // namespace SuitProtocol::FirstPerson
