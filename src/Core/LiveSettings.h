#pragma once

#include "Core/Types.h"

#include <array>

namespace SuitProtocol
{
    struct LiveSettings
    {
        BehaviorMode mode{ BehaviorMode::Automatic };
        StowDisplayMode stowDisplay{ StowDisplayMode::Clipped };
        bool companionEnabled{ true };
        std::array<float, 3> hipOffsetCm{}; // right, forward, up
        std::uint64_t hipFitsRevision{};
        bool showUnownedHelmets{};

        constexpr bool ShowStowedHelmet() const noexcept { return stowDisplay != StowDisplayMode::Hidden; }
        constexpr bool UseBeltClip() const noexcept { return stowDisplay == StowDisplayMode::Clipped; }

        bool operator==(const LiveSettings&) const = default;
    };
}
