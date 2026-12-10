#pragma once

#include "Core/HelmetVariation.h"
#include "Core/Runtime.h"

#include <string_view>

namespace SuitProtocol
{
    enum class RedirectAudioCue : std::uint8_t
    {
        None = 0,
        FirstPersonEquip,
        FirstPersonRemove,
        HellerEquip
    };

    struct RedirectMotionInput
    {
        RedirectKind kind{ RedirectKind::LowerToStow };
        std::string_view activeNode;
        float currentFrame{};
        float progress{};
        bool firstPerson{};
        bool beltClip{ true };
        bool manualRequest{};
        bool urgent{};
        bool handPropAlive{};
        HelmetEquip chosenStyle{ HelmetEquip::Lin };
    };

    struct RedirectMotionPlan
    {
        const char* targetNode{};
        float targetFrame{};
        float blendInSec{ 0.24F };
        float speed{ 1.05F };
        float estimatedGapMm{};
        RedirectAudioCue audioCue{ RedirectAudioCue::None };
        bool armFirstPersonStowAudio{};
        bool armThirdPersonHoldAudioCut{};
        bool recoverFirstPersonFade{};
        bool commitVariationChoice{};
        HelmetEquip committedStyle{ HelmetEquip::Lin };
    };

    bool IsLoweringNode(std::string_view node) noexcept;
    bool IsPickupNode(std::string_view node) noexcept;
    bool IsStowingNode(std::string_view node) noexcept;
    bool IsHellerNode(std::string_view node) noexcept;
    bool IsTuckedNode(std::string_view node) noexcept;

    RedirectMotionPlan PlanRedirectMotion(const RedirectMotionInput& input) noexcept;
}
