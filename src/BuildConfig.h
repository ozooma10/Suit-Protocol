#pragma once

// Compile-time build flavor switch set by xmake.lua:
//   SUIT_PROTOCOL_DEV_TELEMETRY = 1 -> Development build with F10/F11 per-frame final-pose
//                                      and helmet/carabiner mesh CSV telemetry capture.
//   SUIT_PROTOCOL_DEV_TELEMETRY = 0 -> Clean distribution release build (zero telemetry hooks,
//                                      zero extra input hooks, zero capture code).
#ifndef SUIT_PROTOCOL_DEV_TELEMETRY
#define SUIT_PROTOCOL_DEV_TELEMETRY 0
#endif

namespace SuitProtocol::Build
{
    inline constexpr bool kDevTelemetry = (SUIT_PROTOCOL_DEV_TELEMETRY != 0);
}
