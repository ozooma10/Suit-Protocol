#pragma once

namespace SuitProtocol::HelmetScenes
{
    // These scenes and their attach/fit cues form one authored runtime contract.
    inline constexpr char Seal[] = "suitprotocol.route.helmet.stowed_to_head";
    inline constexpr char SealFromHold[] = "suitprotocol.route.helmet.held_to_head";
    inline constexpr char Unseal[] = "suitprotocol.route.helmet.head_to_stowed";
    inline constexpr char UnsealHold[] = "suitprotocol.route.helmet.head_to_held";
    inline constexpr char Hold[] = "suitprotocol.route.helmet.hold";
}
