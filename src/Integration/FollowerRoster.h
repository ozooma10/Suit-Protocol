#pragma once

#include "Core/FollowerDiscovery.h"

#include <cstdint>
#include <optional>

namespace SuitProtocol::FollowerRoster
{
    // Read SQ_Followers.ActiveFollowers and each actor's vanilla FollowerState.
    // A missing snapshot asks the caller to use the Papyrus adapter.
    FollowerSnapshot Read(FollowerMembers& confirmed);

    // Attach or find the player-owned event listener. Zero disarms an existing
    // instance. Its asynchronous acknowledgment confirms event registration.
    bool Subscribe(std::int32_t token);
}
