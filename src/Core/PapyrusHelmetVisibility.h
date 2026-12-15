#pragma once

#include "Core/ApparelVisibility.h"
#include "Core/FavoriteHelmetPolicy.h"

namespace SuitProtocol
{
    [[nodiscard]] constexpr bool IsPlayerHelmetCondition(std::uint32_t conditionID, std::uint32_t subjectID) noexcept
    {
        // Starfield.esm ActorShouldShowSpacesuitHelmet
        return conditionID == 0x000BEA53U && subjectID == kPlayerFormID;
    }

    // Follow the same head visibility cue as the apparel mask, even mid-animation.
    [[nodiscard]] constexpr bool ResolvePlayerHelmetCondition(
        bool original, const FavoriteHelmetSnapshot& player, HelmetMaskOverride mode) noexcept
    {
        if (!player.ready || player.excluded || !player.equippedHelmet) return original;
        if (mode == HelmetMaskOverride::Sealed) return true;
        if (mode == HelmetMaskOverride::Unsealed) return false;
        return original;
    }
}
