#pragma once

#include <array>
#include <cstddef>

namespace SuitProtocol
{
    template <class Enum, std::size_t Size>
    const char* EnumName(Enum value, const std::array<const char*, Size>& names)
    {
        const auto index = static_cast<std::size_t>(value);
        return index < names.size() ? names[index] : "INVALID";
    }

    constexpr std::array kTargetNames{ "UNSEALED", "SEALED" };
    constexpr std::array kEnvironmentNames{ "UNKNOWN", "BREATHABLE", "EXPOSED" };
    constexpr std::array kEnvironmentSourceNames{ "UNKNOWN", "EXPLICIT", "NOT_SEALED_KEYWORD", "PLANET_ATMOSPHERE", "VANILLA_POLICY", "AIRLOCK_INTERIOR" };
    constexpr std::array kModeNames{ "AUTOMATIC", "MANUAL" };
    constexpr std::array kDeferralNames{ "NONE", "COMBAT", "WEAPON_DRAWN", "SPRINTING", "AIRBORNE", "SWIMMING", "MENU", "LOADING",
        "DIALOGUE", "FURNITURE", "SCRIPTED_SCENE", "EXTERNAL_SCENE", "NO_FITTED_PROFILE" };
    constexpr std::array kPhaseNames{ "UNSEALED", "SEALING", "SEALED", "UNSEALING", "RECONCILING" };
    constexpr std::array kRequestReasonNames{ "UNSAFE_ENVIRONMENT", "MANUAL", "COMBAT", "EXTERNAL_POLICY", "AUTOMATIC_SAFE_AREA",
        "COSMETIC", "ANTICIPATED_EXPOSURE" };
    constexpr std::array kStyleNames{ "FULL", "QUICK", "INSTANT", "ADAPTIVE" };
    constexpr std::array kInterruptReasonNames{ "MOVEMENT", "HIT", "COMBAT", "WEAPON_DRAWN", "CELL_CHANGED", "EQUIPMENT_CHANGED",
        "LOADING", "EXTERNAL_SCENE", "MENU", "DIALOGUE", "FURNITURE" };

}
