#pragma once

#include "Core/HelmetVariation.h"
#include <array>

namespace SuitProtocol::HelmetScenes
{
    // These scenes and their attach/fit cues form one authored runtime contract.
    inline constexpr char Seal[] = "suitprotocol.route.helmet.stowed_to_head";
    inline constexpr char SealFromHold[] = "suitprotocol.route.helmet.held_to_head";
    inline constexpr char Unseal[] = "suitprotocol.route.helmet.head_to_stowed";
    inline constexpr char UnsealHold[] = "suitprotocol.route.helmet.head_to_held";
    inline constexpr char AbortToStowed[] = "suitprotocol.route.helmet.abort_to_stowed";
    inline constexpr char AbortToStowedStow[] = "suitprotocol.route.helmet.abort_to_stowed/segment-2";
    inline constexpr char Hold[] = "suitprotocol.route.helmet.hold";
    inline constexpr char SealHeller[] = "suitprotocol.route.helmet.stowed_to_head.heller";
    inline constexpr char SealFromHoldHeller[] = "suitprotocol.route.helmet.held_to_head.heller";

    inline constexpr char UnsealConstellation[] = "suitprotocol.route.helmet.head_to_stowed.constellation";
    inline constexpr char UnsealHoldConstellation[] = "suitprotocol.route.helmet.head_to_held.constellation";
    inline constexpr char Equip1P[] = "suitprotocol.helmet_1p_equip";
    inline constexpr char Remove1P[] = "suitprotocol.helmet_1p_remove";

    inline constexpr std::array All{ Seal, SealFromHold, Unseal, UnsealHold, AbortToStowed, Hold,
        SealHeller, SealFromHoldHeller, UnsealConstellation, UnsealHoldConstellation, Equip1P, Remove1P };

    inline const char* Equip(HelmetEquip style, bool fromHold)
    {
        if (style == HelmetEquip::Heller) return fromHold ? SealFromHoldHeller : SealHeller;
        return fromHold ? SealFromHold : Seal;
    }
    inline const char* Remove(bool manual)
    {
        return manual ? UnsealHold : Unseal;
    }
}
