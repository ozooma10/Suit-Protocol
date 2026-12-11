#pragma once

#include "Core/ApparelVisibility.h"

#include <cstdint>

namespace RE { class Actor; }

namespace SuitProtocol::ApparelVisibilityHook
{
    // Hooks Actor::ComputeApparelVisibilityMask (vtable slot 0x134 on Actor &
    // PlayerCharacter plus all direct engine call sites) so Suit Protocol overrides
    // only the helmet/headwear visibility bits without mutating Actor Values.
    bool Install();
    bool Installed() noexcept;

    // Evaluates Starfield's (and any chained SFSE plugins') unmodified visibility
    // mask for `actor`, bypassing only Suit Protocol's own override.
    std::uint32_t QueryVanillaMask(RE::Actor& actor);

    // Sets or clears Suit Protocol's helmet mask override for `actorFormID`.
    // Thread-safe for concurrent engine queries.
    void SetOverride(std::uint32_t actorFormID, HelmetMaskOverride mode);
    void ClearOverride(std::uint32_t actorFormID);
    void ClearAllOverrides();
    [[nodiscard]] HelmetMaskOverride CurrentOverride(std::uint32_t actorFormID) noexcept;

    // Applies the actor's computed visibility mask immediately in the verified frame
    // drain when only helmet/headwear bits (0x12) changed. Full-outfit transitions
    // remain on vanilla's normal update path.
    // Returns false when the actor's process is temporarily unavailable; retry next tick.
    bool RefreshActorApparel(RE::Actor& actor);
}
