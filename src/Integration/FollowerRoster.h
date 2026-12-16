#pragma once

#include "Core/FollowerDiscovery.h"

#include <cstdint>
#include <optional>

namespace SuitProtocol::FollowerRoster
{
    // Read SQ_Followers.ActiveFollowers and each actor's vanilla FollowerState.
    // A missing snapshot asks the caller to use the Papyrus adapter.
    FollowerSnapshot Read(FollowerMembers& confirmed);
}
