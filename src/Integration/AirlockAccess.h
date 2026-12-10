#pragma once

#include "Core/AirlockCycle.h"

#include <cstdint>
#include <optional>
#include <span>

namespace SuitProtocol::AirlockAccess
{
    // The native equivalent of SuitProtocolAirlock.Poll, for vanilla SQ_Airlock
    // chambers: the chamber trigger (or, for an activation, the nearest
    // airlock trigger within 12 m), its linked inner and outer doors and
    // their open states, and whether the player and the companion occupy it.
    // Frame drain only. Null when a required native function or the chamber
    // reference walk is unavailable; an empty snapshot is a completed check.
    std::optional<AirlockSnapshot> Read(std::uint32_t cell, std::uint32_t activation, std::uint32_t volume,
        std::span<const std::uint32_t> companions);

    // True when a companion carrying ENV_Actor_InAirlockInterior is outside any
    // SQ_Airlock trigger volume and shares an unobstructed solid-world line with
    // the exposed player, proving the vanilla airlock alias entry is stale.
    // Frame drain only.
    bool IsStaleAirlockInteriorCompanion(RE::Actor& player, RE::Actor& companion);

    // Calls vanilla SQ_Airlock_QuestScript.RemoveActorFromInsideActorsAlias so
    // both vanilla apparel and Suit Protocol see the actor as outside again.
    bool ClearStaleInsideAirlock(RE::Actor& actor);
}
