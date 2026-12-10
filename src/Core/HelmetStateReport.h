#pragma once

#include "Core/Types.h"

#include <cstdint>

namespace SuitProtocol
{
    // Helmet state as SuitProtocolNative reports it. The numbers are script API.
    struct HelmetStateReport
    {
        static constexpr std::int8_t kNotHandled = -1;
        static constexpr std::int8_t kOn = 2;

        std::int8_t state{ kNotHandled };    // 0 off, 1 putting on, 2 on, 3 taking off
        std::int8_t location{ kNotHandled }; // 0 head, 1 hand, 2 hip

        bool operator==(const HelmetStateReport&) const = default;
    };

    static_assert(static_cast<int>(Phase::Unsealed) == 0 && static_cast<int>(Phase::Sealing) == 1 &&
        static_cast<int>(Phase::Sealed) == HelmetStateReport::kOn && static_cast<int>(Phase::Unsealing) == 3);
    static_assert(static_cast<int>(HelmetCarrier::Head) == 0 && static_cast<int>(HelmetCarrier::Hand) == 1 &&
        static_cast<int>(HelmetCarrier::Hip) == 2);

    // handled: the actor wears a helmet this mod presents, not one left to vanilla.
    constexpr HelmetStateReport ReportHelmetState(const Status& status, bool handled)
    {
        if (!handled || status.phase == Phase::Reconciling) return {};
        return { static_cast<std::int8_t>(status.phase), static_cast<std::int8_t>(status.carrier) };
    }
}
