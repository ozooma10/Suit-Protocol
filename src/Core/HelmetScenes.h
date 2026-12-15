#pragma once

#include "Core/HelmetVariation.h"
#include <array>
#include <string>
#include <string_view>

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
    inline constexpr char HoldStowRoute[] = "suitprotocol.route.helmet.hold/segment-3";
    inline constexpr char SealHeller[] = "suitprotocol.route.helmet.stowed_to_head.heller";
    inline constexpr char SealFromHoldHeller[] = "suitprotocol.route.helmet.held_to_head.heller";

    inline constexpr char UnsealConstellation[] = "suitprotocol.route.helmet.head_to_stowed.constellation";
    inline constexpr char UnsealHoldConstellation[] = "suitprotocol.route.helmet.head_to_held.constellation";

    inline constexpr char SealTucked[] = "suitprotocol.route.helmet.stowed_to_head.tucked";
    inline constexpr char UnsealTucked[] = "suitprotocol.route.helmet.head_to_stowed.tucked";
    inline constexpr char UnsealHoldTucked[] = "suitprotocol.route.helmet.head_to_held.tucked";
    inline constexpr char AbortToStowedTucked[] = "suitprotocol.route.helmet.abort_to_stowed.tucked";
    inline constexpr char AbortToStowedTuckedStow[] = "suitprotocol.route.helmet.abort_to_stowed.tucked/segment-2";
    inline constexpr char HoldTucked[] = "suitprotocol.route.helmet.hold.tucked";
    inline constexpr char HoldTuckedStowRoute[] = "suitprotocol.route.helmet.hold.tucked/segment-3";
    inline constexpr char SealHellerTucked[] = "suitprotocol.route.helmet.stowed_to_head.heller.tucked";

    inline constexpr char Equip1P[] = "suitprotocol.helmet_1p_equip";
    inline constexpr char Remove1P[] = "suitprotocol.helmet_1p_remove";

    inline constexpr std::array All{ Seal, SealFromHold, Unseal, UnsealHold, AbortToStowed, Hold,
        SealHeller, SealFromHoldHeller, UnsealConstellation, UnsealHoldConstellation,
        SealTucked, UnsealTucked, UnsealHoldTucked, AbortToStowedTucked, HoldTucked, SealHellerTucked,
        Equip1P, Remove1P };

    // OSF tracks the exact node ID. The timing planners share the same frames
    // and cues for either hand, including intermediate hold and abort segments.
    inline constexpr std::string_view LeftSuffix = ".left";
    inline std::string_view BaseNode(std::string_view node) noexcept
    {
        if (node.ends_with(LeftSuffix)) node.remove_suffix(LeftSuffix.size());
        return node;
    }
    inline std::string PlaybackNode(std::string_view node, bool leftHand)
    {
        node = BaseNode(node);
        std::string id{ node };
        if (leftHand && node.starts_with("suitprotocol.route.helmet.") && !node.contains(".tucked"))
            id.append(LeftSuffix);
        return id;
    }

    inline const char* Equip(HelmetEquip style, bool fromHold, bool beltClip = true)
    {
        if (style == HelmetEquip::Heller) {
            return fromHold ? SealFromHoldHeller : (beltClip ? SealHeller : SealHellerTucked);
        }
        return fromHold ? SealFromHold : (beltClip ? Seal : SealTucked);
    }
    inline const char* Remove(bool manual, bool beltClip = true)
    {
        if (manual) return beltClip ? UnsealHold : UnsealHoldTucked;
        return beltClip ? Unseal : UnsealTucked;
    }
    inline const char* Abort(bool beltClip = true)
    {
        return beltClip ? AbortToStowed : AbortToStowedTucked;
    }
    inline const char* AbortStow(bool beltClip = true)
    {
        return beltClip ? AbortToStowedStow : AbortToStowedTuckedStow;
    }
    inline const char* HoldRoute(bool beltClip = true)
    {
        return beltClip ? Hold : HoldTucked;
    }
    inline const char* HoldStow(bool beltClip = true)
    {
        return beltClip ? HoldStowRoute : HoldTuckedStowRoute;
    }
}
