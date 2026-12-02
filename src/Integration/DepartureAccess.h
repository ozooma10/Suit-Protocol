#pragma once

#include <cstdint>
#include <optional>

namespace SuitProtocol::DepartureAccess
{
    // The native equivalent of SuitProtocolDeparture.Poll: the door exists, is
    // enabled, unlocked and not an inaccessible door, sits in the expected cell
    // with the player, and the player's head has a direct line of sight to its
    // interaction point. Frame drain only. Null when the engine functions fail
    // their startup check; callers then fall back to Papyrus.
    std::optional<bool> Accessible(std::uint32_t cell, std::uint32_t door);
}
