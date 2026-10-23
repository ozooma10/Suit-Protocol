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
    inline constexpr char Hold[] = "suitprotocol.route.helmet.hold";
    inline constexpr char SealHeller[] = "suitprotocol.route.helmet.stowed_to_head.heller";
    inline constexpr char SealFromHoldHeller[] = "suitprotocol.route.helmet.held_to_head.heller";
    inline constexpr char SealFromSide[] = "suitprotocol.route.helmet.side_to_head";
    inline constexpr char SealFromSideHeller[] = "suitprotocol.route.helmet.side_to_head.heller";
    inline constexpr char UnsealSide[] = "suitprotocol.route.helmet.head_to_stowed.side";
    inline constexpr char UnsealGesture[] = "suitprotocol.route.helmet.head_to_stowed.gesture";
    inline constexpr char UnsealHoldSide[] = "suitprotocol.route.helmet.head_to_held.side";
    inline constexpr char UnsealHoldGesture[] = "suitprotocol.route.helmet.head_to_held.gesture";
    inline constexpr char HoldSide[] = "suitprotocol.route.helmet.hold.side";
    inline constexpr char HoldGesture[] = "suitprotocol.route.helmet.hold.gesture";

    inline constexpr std::array All{ Seal, SealFromHold, Unseal, UnsealHold, Hold,
        SealHeller, SealFromHoldHeller, SealFromSide, SealFromSideHeller,
        UnsealSide, UnsealGesture, UnsealHoldSide, UnsealHoldGesture, HoldSide, HoldGesture };

    inline const char* Equip(HelmetEquip style, bool fromHold, bool fromSide)
    {
        if (style == HelmetEquip::Heller) return fromHold ? (fromSide ? SealFromSideHeller : SealFromHoldHeller) : SealHeller;
        return fromHold ? (fromSide ? SealFromSide : SealFromHold) : Seal;
    }
    inline const char* Remove(HelmetCarry style, bool manual)
    {
        if (style == HelmetCarry::Side) return manual ? UnsealHoldSide : UnsealSide;
        if (style == HelmetCarry::Gesture) return manual ? UnsealHoldGesture : UnsealGesture;
        return manual ? UnsealHold : Unseal;
    }
    inline const char* Carry(HelmetCarry style)
    {
        return style == HelmetCarry::Front ? Hold : style == HelmetCarry::Side ? HoldSide : HoldGesture;
    }
}
