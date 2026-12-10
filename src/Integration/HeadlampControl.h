#pragma once

#include "Core/HeadlampPolicy.h"

#include <optional>

namespace RE { class Actor; }

namespace SuitProtocol::HeadlampControl
{
    // All methods require OSF Animation's verified game-thread frame drain.
    // Fail closed if Address Library resolution, entry prologues, or actor vtable
    // verification do not match Starfield 1.16.244 expectations.

    // Reads authoritative live headlamp state:
    // - Player: global `g_PlayerFlashlightOn` (AddrLib 897022).
    // - Companion: animation graph bool variable `"bHelmetLightIsOn"`.
    // Returns std::nullopt when unavailable or engine mutations are blocked.
    std::optional<bool> ReadHeadlampOn(RE::Actor* actor, bool isPlayer) noexcept;

    // Sets headlamp state using mismatch-gated native entry points:
    // - Player: `PlayerCharacter::ToggleFlashlight()` (AddrLib 102919) when state differs.
    // - Companion: `Actor` vtable slot `0x76` (AddrLib 101156) when state differs.
    // Returns true when the requested state was confirmed or cleanly applied.
    bool SetHeadlampOn(RE::Actor* actor, bool isPlayer, bool on) noexcept;

    // Sends interior helmet visor face-light animation graph event (`"FaceLightOn"` / `"FaceLightOff"`).
    bool SetFaceLightOn(RE::Actor* actor, bool on) noexcept;

    struct ApplyResult
    {
        bool headlampApplied{};
        bool confirmedOff{};
    };

    // Applies a HeadlampPolicy command on the game thread.
    ApplyResult ApplyCommand(RE::Actor* actor, bool isPlayer, const HeadlampCommand& command) noexcept;
}
