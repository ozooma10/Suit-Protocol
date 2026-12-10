#pragma once

#include "Core/FirstPersonJuice.h"

namespace SuitProtocol::FirstPersonCameraHook
{
    // Enable only on verified Starfield builds matching the audited vtable/slot IDs.
    void SetRawLayoutSupport(bool supported) noexcept;

    // Safe, idempotent, address-verified installation of FirstPersonState::GetRotation
    // (VTABLE 459617, slot 13 -> AddrLib 113322). Fails gracefully to no-op on mismatch.
    bool Install();
    bool Installed() noexcept;

    // Lock-free game-thread publication of the active additive micro-impulse.
    void PublishImpulse(const FirstPerson::CameraImpulseOutput& impulse) noexcept;
    void Clear() noexcept;
} // namespace SuitProtocol::FirstPersonCameraHook
