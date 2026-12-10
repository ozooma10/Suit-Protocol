#pragma once

namespace SuitProtocol::HelmetAcoustics
{
    // Toggles vanilla Starfield's Wwise State_PlayerHelmet ("On" when visually sealed,
    // "Off" when visually unsealed/carried/stowed/unequipped) through prologue-verified
    // AK::SoundEngine::SetState (AddrLib 150424). Idempotent unless force=true.
    bool SetPlayerHelmetAcousticState(bool sealed, bool force = false) noexcept;

    // Clears the cached acoustic state so the next sync re-asserts cleanly after
    // world replacement, save load, or helmet equipment changes.
    void ResetCachedState() noexcept;

    // Diagnostic/test helper reporting whether the native AK::SoundEngine::SetState
    // entry point passed prologue verification on this runtime.
    bool IsAvailable() noexcept;
} // namespace SuitProtocol::HelmetAcoustics
