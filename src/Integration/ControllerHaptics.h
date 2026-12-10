#pragma once

#include "Core/HapticPatterns.h"

namespace SuitProtocol::ControllerHaptics
{
    // True when Starfield's BSInputDeviceManager currently reports an active gamepad
    // (byte at +0x60 <= 1) rather than keyboard/mouse.
    bool IsGamepadActive() noexcept;

    // Triggers a subtle player-only haptic micro-pulse through Starfield's native
    // AddControllerRumble (AddrLib 124243). Clean no-op when M&K is active or unavailable.
    bool TriggerPlayerCue(HapticCue cue) noexcept;
    bool TriggerPlayerPulse(HapticPulse pulse) noexcept;

    bool IsAvailable() noexcept;
} // namespace SuitProtocol::ControllerHaptics
