#pragma once

#include "Core/Types.h"

namespace SuitProtocol
{
    struct LiveSettings
    {
        BehaviorMode mode{ BehaviorMode::Automatic };
        StowDisplayMode stowDisplay{ StowDisplayMode::Clipped };
        bool companionEnabled{ true };

        constexpr bool ShowStowedHelmet() const noexcept { return stowDisplay != StowDisplayMode::Hidden; }
        constexpr bool UseBeltClip() const noexcept { return stowDisplay == StowDisplayMode::Clipped; }

        bool operator==(const LiveSettings&) const = default;
    };
}
