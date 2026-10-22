#pragma once

#include "Core/Types.h"

namespace SuitProtocol
{
    struct LiveSettings
    {
        BehaviorMode mode{ BehaviorMode::Automatic };
        bool helmetProxyEnabled{ true };
        bool companionEnabled{ true };

        // Built-in behavior; no saved settings override these defaults.
        ProtocolConfig protocol;
        AnimationStyle automaticStyle{ AnimationStyle::Adaptive };
        AnimationStyle manualStyle{ AnimationStyle::Adaptive };
        // Built-in timing for automatic behavior.
        // Automatic motion keeps waiting this long after combat ends.
        float combatUnsealHoldSeconds{ 4.0F };
        // Start sealing when the player walks at an exit whose destination is a
        // confirmed exposed exterior, instead of waiting for the far side.
        bool departureAnticipation{ true };

        bool operator==(const LiveSettings&) const = default;
    };
}
