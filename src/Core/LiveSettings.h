#pragma once

#include "Core/Types.h"

namespace SuitProtocol
{
    struct LiveSettings
    {
        BehaviorMode mode{ BehaviorMode::Automatic };
        ProtocolConfig protocol;
        AnimationStyle automaticStyle{ AnimationStyle::Adaptive };
        AnimationStyle manualStyle{ AnimationStyle::Adaptive };
        // Automatic motion keeps waiting this long after combat ends.
        float combatUnsealHoldSeconds{ 4.0F };
        bool helmetProxyEnabled{ true };
        bool companionEnabled{ true };

        bool operator==(const LiveSettings&) const = default;
    };
}
