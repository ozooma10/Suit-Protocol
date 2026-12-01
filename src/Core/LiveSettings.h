#pragma once

#include "Core/Types.h"

namespace SuitProtocol
{
    struct LiveSettings
    {
        BehaviorMode mode{ BehaviorMode::Automatic };
        bool helmetProxyEnabled{ true };
        bool companionEnabled{ true };

        bool operator==(const LiveSettings&) const = default;
    };
}
