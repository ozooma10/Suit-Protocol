#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string_view>

namespace SuitProtocol
{
    enum class HapticCue : std::uint8_t
    {
        CarabinerSnap,
        CollarLock,
        PressurizeHiss,
        GasketBreak,
        Count
    };

    // Subtle micro-pulse recipe for Starfield's native AddControllerRumble consumer.
    // Left motor = low-frequency weight/thud; right motor = crisp high-frequency click/flutter.
    struct HapticPulse
    {
        float leftStrength{};     // [0.0, 1.0]
        float rightStrength{};    // [0.0, 1.0]
        float durationSeconds{};  // (0.0, 0.25] s
    };

    inline constexpr float kMaxHapticStrength = 1.0F;
    inline constexpr float kMaxHapticDurationSeconds = 0.250F;

    inline constexpr HapticPulse SanitizeHapticPulse(HapticPulse pulse) noexcept
    {
        const auto clampStrength = [](float v) noexcept {
            return (v > 0.0F && v <= kMaxHapticStrength) ? v : (v > kMaxHapticStrength ? kMaxHapticStrength : 0.0F);
        };
        const auto clampDuration = [](float v) noexcept {
            return (v > 0.0F && v <= kMaxHapticDurationSeconds)
                ? v
                : (v > kMaxHapticDurationSeconds ? kMaxHapticDurationSeconds : 0.0F);
        };
        pulse.leftStrength = clampStrength(pulse.leftStrength);
        pulse.rightStrength = clampStrength(pulse.rightStrength);
        pulse.durationSeconds = clampDuration(pulse.durationSeconds);
        return pulse;
    }

    inline constexpr HapticPulse HapticPatternFor(HapticCue cue) noexcept
    {
        switch (cue) {
        case HapticCue::CarabinerSnap:
            // Crisp tiny metallic wire-gate click.
            return { .leftStrength = 0.00F, .rightStrength = 0.18F, .durationSeconds = 0.025F };
        case HapticCue::CollarLock:
            // Weighty bayonet collar detent thud.
            return { .leftStrength = 0.28F, .rightStrength = 0.14F, .durationSeconds = 0.045F };
        case HapticCue::PressurizeHiss:
            // Soft pneumatic pressure equalization flutter.
            return { .leftStrength = 0.00F, .rightStrength = 0.10F, .durationSeconds = 0.120F };
        case HapticCue::GasketBreak:
            // Subtle dry rubber gasket suction release.
            return { .leftStrength = 0.16F, .rightStrength = 0.00F, .durationSeconds = 0.035F };
        default:
            return {};
        }
    }

    inline constexpr std::string_view HapticCueName(HapticCue cue) noexcept
    {
        switch (cue) {
        case HapticCue::CarabinerSnap: return "CarabinerSnap";
        case HapticCue::CollarLock: return "CollarLock";
        case HapticCue::PressurizeHiss: return "PressurizeHiss";
        case HapticCue::GasketBreak: return "GasketBreak";
        default: return "Unknown";
        }
    }
} // namespace SuitProtocol
