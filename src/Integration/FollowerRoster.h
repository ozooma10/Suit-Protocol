#pragma once

#include "Core/FollowerDiscovery.h"

#include <cstdint>
#include <optional>

namespace SuitProtocol::FollowerRoster
{
    struct Sample
    {
        std::uint32_t actor{};
        FollowerState state{ FollowerState::None };
        bool operator==(const Sample&) const = default;
    };

    // The native equivalent of SuitProtocolFollowers.Poll: the active companion
    // (SQ_Companions alias ActiveCompanion) while it is also an active follower
    // (SQ_Followers alias ActiveFollowers), with vanilla's FollowerState.
    // Frame drain only. Null when the forms are missing or the quest alias
    // layout fails its self-check; callers then fall back to Papyrus.
    std::optional<Sample> Read();

    // Attach or find the player-owned event listener. Zero disarms an existing
    // instance. Its asynchronous acknowledgment confirms event registration.
    bool Subscribe(std::int32_t token);
}
